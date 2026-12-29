"""Copy a running tune.sh job to this computer again and again (TUNE-03). Read-only on the server.

    python3 scripts/tune_backup.py --ssh "ssh -p PORT root@ADDRESS"

Game logs only grow, so each round sends just the new lines. Local files are never deleted.
Every round ends with the check that `spsa.py run` makes before it resumes. Stops after DONE.
"""

import argparse
import io
import os
import shlex
import subprocess
import tarfile
import time
from hashlib import sha256
from pathlib import Path

MARK = b"\n@@tune-backup@@\n"
SSH = "-C -o BatchMode=yes -o ConnectTimeout=20 -o ServerAliveInterval=15 -o ServerAliveCountMax=4"


def remote(shell, command, timeout=900):
    """Output of one command. Anything that the login prints comes before the mark."""
    command = f"printf '\\n@@tune-backup@@\\n'; {command}"
    try:
        done = subprocess.run([*shell, command], check=False, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired as exc:
        raise ConnectionError(f"no answer in {timeout} s") from exc
    _, mark, data = done.stdout.partition(MARK)
    if done.returncode or not mark:
        reason = done.stderr.decode(errors="replace").strip()[-300:]
        raise ConnectionError(f"exit {done.returncode}: {reason}")
    return data


class Backup:
    def __init__(self, shell, folder, output):
        self.shell = shell
        self.folder = folder
        self.output = output
        self.seen = {}

    def run(self, command):
        return remote(self.shell, f"cd {shlex.quote(self.folder)} && {command}")

    def sync(self):
        """One round. Returns the number of new bytes that were stored."""
        listing = self.run("find runs -type f ! -name lock -printf '%s %T@ %p\\n'").decode()
        files = {}
        for line in listing.splitlines():
            size, changed, name = line.split(" ", 2)
            if ".." in Path(name).parts or not name.startswith("runs/"):
                raise ValueError(f"unexpected remote path {name}")
            files[name] = (int(size), changed)
        # The checkpoint travels before the log. One that is ahead of its log could not be resumed.
        logs = [n for n in files if n.endswith(".jsonl")]
        small = [n for n in files if n not in logs and self.seen.get(n) != files[n]]
        stored = self.fetch_small(small) if small else 0
        self.seen |= {n: files[n] for n in small}
        return stored + sum(self.fetch_log(n, files[n][0]) for n in sorted(logs))

    def fetch_small(self, names):
        quoted = " ".join(map(shlex.quote, names))
        # tar exits with 1 when a file grows meanwhile, such as tune.log.
        raw = self.run(f"{{ tar cf - {quoted} || [ $? = 1 ]; }}")
        stored = 0
        with tarfile.open(fileobj=io.BytesIO(raw)) as archive:
            members = {m.name: m for m in archive if m.isfile() and m.name in names}
            data = {n: archive.extractfile(m).read() for n, m in members.items()}
        plan = "runs/spsa/manifest.json"
        old = self.output / plan
        if plan in data and old.exists() and old.read_bytes() != data[plan]:
            raise ValueError(f"the server runs another plan than {self.output}, use a new --output")
        for name, content in data.items():
            path = self.output / name
            if path.exists() and path.read_bytes() == content:
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            temp = path.with_name(path.name + ".part")
            temp.write_bytes(content)
            temp.chmod(members[name].mode & 0o777)
            os.replace(temp, path)
            stored += len(content)
        return stored

    def fetch_log(self, name, size):
        path = self.output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        have = path.read_bytes() if path.exists() else b""
        if size == len(have) and have:
            command = f"head -c {size} {shlex.quote(name)} | sha256sum"
            if self.run(command).split()[0].decode() == sha256(have).hexdigest():
                return 0
        file = shlex.quote(name)
        raw = self.run(f"head -c {len(have)} {file} | sha256sum && tail -c +{len(have) + 1} {file}")
        digest, _, new = raw.partition(b"\n")
        if digest.split()[0].decode() != sha256(have).hexdigest():
            # A shard that was cut off is played again under the same name. Keep both.
            count = len(list(path.parent.glob(path.name + ".old*")))
            os.replace(path, path.with_name(f"{path.name}.old{count + 1}"))
            return self.fetch_log(name, size)
        new = new[: new.rfind(b"\n") + 1]  # The last line may still be in the making.
        with path.open("ab") as out:
            out.write(new)
            out.flush()
            os.fsync(out.fileno())
        return len(new)

    def last_step(self):
        path = self.output / "runs/tune.log"
        lines = path.read_text(errors="replace").splitlines() if path.exists() else []
        marks = [x for x in lines if x.startswith(("step", "update", "FAILED", "DONE"))]
        return marks[-1] if marks else "no tune.log yet"


def resumable(output, checker):
    """The same reconstruction as `spsa.py run`: digests, log and checkpoint must agree."""
    import spsa

    pilot = output / "runs/spsa"
    if not (pilot / "pairs.jsonl").exists() or not (pilot / "checkpoint.json").exists():
        return "no plan yet"
    manifest, ident, book = spsa.load_run(pilot, checker)
    state, _ = spsa.rebuild(pilot, manifest, ident, book)
    done = state.completed * manifest["optimizer"]["pairs"] + len(state.results)
    return f"can resume after update {state.completed}, {done} pairs safe"


def watch(backup, every, check=None, once=False, sleep=time.sleep):
    finished = False
    while True:
        try:
            stored = backup.sync()
            text = f"+{stored / 1024:.0f} KB | {backup.last_step()}"
            if check:
                try:
                    text += f" | {check()}"
                except Exception as exc:  # noqa: BLE001  Never a reason to stop copying.
                    text += f" | WARNING, the copy does not pass the resume check: {exc}"
            print(time.strftime("%H:%M:%S"), text, flush=True)
            if finished or once:
                return
            finished = backup.last_step().startswith("DONE")
            if finished:
                continue  # Files written between the listing and DONE.
        except ConnectionError as exc:
            print(time.strftime("%H:%M:%S"), f"FAILED to connect, will retry: {exc}", flush=True)
            if once:
                raise SystemExit(1) from exc
        sleep(every)


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    build = Path(__file__).resolve().parents[1] / "build/tune03"
    parser.add_argument("--ssh", required=True, help='for example "ssh -p 12345 root@1.2.3.4"')
    parser.add_argument("--folder", default="tune03", help="job folder on the server")
    parser.add_argument("--output", type=Path, default=build / "backup")
    parser.add_argument("--checker", type=Path, default=build / "bin/checker")
    parser.add_argument("--every", type=int, default=120, help="seconds between two rounds")
    parser.add_argument("--once", action="store_true")
    args = parser.parse_args()
    program, *rest = shlex.split(args.ssh)
    shell = [program, *(SSH.split() if Path(program).name == "ssh" else []), *rest]
    backup = Backup(shell, args.folder, args.output)
    try:
        watch(backup, args.every, lambda: resumable(args.output, args.checker), args.once)
        print(f"backup in {args.output}/runs")
    except KeyboardInterrupt:
        print("stopped. The server goes on, start this again to continue the backup.")
    except ValueError as exc:
        raise SystemExit(f"STOPPED, the copy needs attention: {exc}") from exc


if __name__ == "__main__":
    main()
