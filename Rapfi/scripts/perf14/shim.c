/* PERF-14 LD_PRELOAD shim for the unmodified engine. Linux x86-64 only, never shipped.
 *
 *   clang -O2 -Wall -fPIC -shared -fno-omit-frame-pointer shim.c -o shim.so
 *
 * P14_CACHE=off   return null for the nothrow new[] of MainPolicyCache, any other value passes it on
 * P14_LOG=path    write the clock calls and counters here at exit
 * P14_EVENTS=t:c  comma separated perf type:config pairs in hex (up to 8), one group per thread
 *
 * The engine calls steady_clock::now only inside its own now(), so the frame above gives the real
 * caller. The groups are read on every clock call of the main thread. Command::benchmark makes two
 * such calls per position, around startThinking and waitForIdle, and those bound the windows. */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <link.h>
#include <linux/perf_event.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

enum { CACHE_BYTES = 16384 * 832, MAX_EVENTS = 8, MAX_THREADS = 64, MAX_CALLS = 4096, MAX_READS = 8192 };

static struct { uint32_t type; uint64_t config; } events[MAX_EVENTS];
static struct { int tid, fd; } threads[MAX_THREADS];
static struct { int64_t ns; uint64_t ret, outer; int tid; } calls[MAX_CALLS];
static struct { int call, tid; uint64_t v[3 + MAX_EVENTS]; } reads[MAX_READS];
static int event_count, thread_count, call_count, read_count, lost;
static int cache_off, requests, refused;
static uint64_t base;
static const char     *log_path;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int main_program(struct dl_phdr_info *info, size_t size, void *data)
{
    (void)size, (void)data;
    base = info->dlpi_addr;
    return 1; /* The first entry is the executable. */
}

__attribute__((constructor)) static void begin(void)
{
    const char *mode = getenv("P14_CACHE"), *list = getenv("P14_EVENTS");
    cache_off = mode && !strcmp(mode, "off");
    log_path  = getenv("P14_LOG");
    dl_iterate_phdr(main_program, NULL);
    while (list && *list && event_count < MAX_EVENTS) {
        char *end;
        events[event_count].type = strtoul(list, &end, 16);
        if (*end != ':')
            break;
        events[event_count++].config = strtoull(end + 1, &end, 16);
        list = *end == ',' ? end + 1 : NULL;
    }
}

static int open_group(int tid)
{
    int leader = -1;
    for (int i = 0; i < event_count; ++i) {
        struct perf_event_attr attr;
        memset(&attr, 0, sizeof attr);
        attr.size           = sizeof attr;
        attr.type           = events[i].type;
        attr.config         = events[i].config;
        attr.exclude_kernel = attr.exclude_hv = 1;
        attr.read_format    = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED
                           | PERF_FORMAT_TOTAL_TIME_RUNNING;
        int fd = syscall(SYS_perf_event_open, &attr, tid, -1, leader, PERF_FLAG_FD_CLOEXEC);
        if (fd < 0) {
            perror("perf14 shim: perf_event_open");
            _exit(97);
        }
        if (leader < 0)
            leader = fd; /* Siblings stay open for the life of the process. */
    }
    return leader;
}

/* Threads never disappear from the table, a finished one keeps its last counts. */
static void open_new_threads(void)
{
    DIR *dir = opendir("/proc/self/task");
    for (struct dirent *e; dir && (e = readdir(dir));) {
        const int tid = atoi(e->d_name);
        int       i   = 0;
        while (i < thread_count && threads[i].tid != tid)
            ++i;
        if (tid && i == thread_count && thread_count < MAX_THREADS) {
            threads[thread_count].tid  = tid;
            threads[thread_count++].fd = open_group(tid);
        }
    }
    if (dir)
        closedir(dir);
}

static void record(int64_t ns, uint64_t ret, uint64_t outer)
{
    const int tid = syscall(SYS_gettid);
    pthread_mutex_lock(&lock);
    if (call_count == MAX_CALLS)
        lost++;
    else {
        calls[call_count].ns    = ns;
        calls[call_count].tid   = tid;
        calls[call_count].ret   = ret - base;
        calls[call_count].outer = outer - base;
        if (event_count && tid == getpid()) {
            open_new_threads();
            for (int i = 0; i < thread_count; ++i) {
                if (read_count == MAX_READS) {
                    lost++;
                    break;
                }
                const ssize_t want = 8 * (3 + event_count);
                if (read(threads[i].fd, reads[read_count].v, want) != want)
                    lost++;
                reads[read_count].call  = call_count;
                reads[read_count++].tid = threads[i].tid;
            }
        }
        call_count++;
    }
    pthread_mutex_unlock(&lock);
}

__attribute__((noinline)) int64_t _ZNSt6chrono3_V212steady_clock3nowEv(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    const int64_t ns = t.tv_sec * 1000000000LL + t.tv_nsec;
    if (log_path) {
        /* [1] returns into the engine's now(): push %rax; call. [2] is that push, [3] its caller. */
        uint64_t *frame = __builtin_frame_address(0);
        record(ns, frame[1], frame[3]);
    }
    return ns;
}

void *_ZnamRKSt9nothrow_t(size_t size, const void *tag)
{
    static void *(*next)(size_t, const void *);
    if (size == CACHE_BYTES) {
        __atomic_add_fetch(&requests, 1, __ATOMIC_RELAXED);
        if (cache_off) {
            __atomic_add_fetch(&refused, 1, __ATOMIC_RELAXED);
            return NULL;
        }
    }
    if (!next)
        next = (void *(*)(size_t, const void *))dlsym(RTLD_NEXT, "_ZnamRKSt9nothrow_t");
    return next(size, tag);
}

__attribute__((destructor)) static void finish(void)
{
    FILE *f = log_path ? fopen(log_path, "w") : NULL;
    if (!f)
        return;
    fprintf(f, "pid %d base %lx events %d lost %d\n", getpid(), base, event_count, lost);
    fprintf(f, "cache %s requests %d refused %d\n", cache_off ? "off" : "on", requests, refused);
    for (int i = 0, r = 0; i < call_count; ++i) {
        fprintf(f, "call %ld %d %lx %lx\n", calls[i].ns, calls[i].tid, calls[i].ret, calls[i].outer);
        for (; r < read_count && reads[r].call == i; ++r) {
            fprintf(f, "read %d", reads[r].tid);
            for (int k = 1; k < 3 + event_count; ++k)
                fprintf(f, " %lu", reads[r].v[k]);
            fputc('\n', f);
        }
    }
    fclose(f);
}
