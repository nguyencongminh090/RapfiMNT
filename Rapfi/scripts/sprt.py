# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2024-2026 Momoku contributors
# Original file is part of Momoku. Copied 2026-12-26 from
# scripts/momoku_tune.py (ec762459), with input checks and corrected labels.
# Distributed under GPL version 3 without any warranty. See ../../Copying.txt.
"""Pentanomial SPRT with logistic Elo hypotheses and regularized bins."""

import dataclasses
import math


def logistic_score(elo: float) -> float:
    return 1.0 / (1.0 + math.pow(10.0, -elo / 400.0))


def score_to_elo(score: float) -> float:
    s = min(max(score, 1e-6), 1.0 - 1e-6)
    return -400.0 * math.log10(1.0 / s - 1.0)


def _pentanomial_max_ll(counts: list[int], target_mu: float) -> float:
    """Constrained MLE log-likelihood max_{q: sum q=1, sum q*x=target_mu} sum n_i log q_i.

    Matches Fishtest's exact Pentanomial GLRT formulation.
    """
    xs = (0.0, 0.25, 0.5, 0.75, 1.0)
    # Regularize lightly (0.5 pseudocount total spread across bins) so degenerate early pairs stay finite.
    reg = [c + 0.1 for c in counts]
    total = sum(reg)
    # Find Lagrange multiplier lam in (lam_min, lam_max) such that sum reg_i*(x_i - mu) / (total + lam*(x_i - mu)) = 0
    # Valid domain requires total + lam * (x_i - mu) > 0 for all i.
    eps = 1e-12
    lam_lo = -1e18
    lam_hi = 1e18
    for x in xs:
        d = x - target_mu
        if d > 0:
            lam_lo = max(lam_lo, -total / d + eps)
        elif d < 0:
            lam_hi = min(lam_hi, -total / d - eps)

    def f(lam: float) -> float:
        return sum(n * (x - target_mu) / (total + lam * (x - target_mu)) for n, x in zip(reg, xs))

    # f(lam) is strictly decreasing in (lam_lo, lam_hi)
    lo, hi = lam_lo, lam_hi
    for _ in range(100):
        mid = 0.5 * (lo + hi)
        if f(mid) > 0:
            lo = mid
        else:
            hi = mid
    lam = 0.5 * (lo + hi)
    ll = 0.0
    for n, x in zip(reg, xs):
        q = n / (total + lam * (x - target_mu))
        ll += n * math.log(max(q, 1e-300))
    return ll


@dataclasses.dataclass
class SprtStats:
    pairs: int
    games: int
    wins: int
    draws: int
    losses: int
    pentanomial: list[int]  # [LL, LD, WL+DD, WD, WW]
    score: float
    elo: float
    elo_err95: float
    nelo: float
    los: float
    llr: float
    lower_bound: float
    upper_bound: float
    status: str  # "running" | "H1" | "H0" | "INCONCLUSIVE"


def compute_pentanomial_sprt(
    pentanomial: list[int],
    wins: int,
    draws: int,
    losses: int,
    elo0: float,
    elo1: float,
    alpha: float = 0.05,
    beta: float = 0.05,
) -> SprtStats:
    if not (0 < alpha < 1 and 0 < beta < 1 and alpha + beta < 1):
        raise ValueError("expected positive alpha and beta with sum below one")
    if not (math.isfinite(elo0) and math.isfinite(elo1) and elo0 < elo1):
        raise ValueError("expected finite elo0 < elo1")
    try:
        mu0, mu1 = logistic_score(elo0), logistic_score(elo1)
    except OverflowError as exc:
        raise ValueError("unrepresentable logistic hypotheses") from exc
    if not 0 < mu0 < mu1 < 1:
        raise ValueError("unrepresentable logistic hypotheses")
    if len(pentanomial) != 5 or any(
        type(n) is not int or n < 0 for n in [*pentanomial, wins, draws, losses]
    ):
        raise ValueError("expected five bins and nonnegative integer counts")
    pairs = sum(pentanomial)
    games = wins + draws + losses
    if games != 2 * pairs or 2 * wins + draws != sum(i * n for i, n in enumerate(pentanomial)):
        raise ValueError("inconsistent W/D/L and pentanomial counts")
    lower = math.log(beta / (1.0 - alpha))
    upper = math.log((1.0 - beta) / alpha)

    if pairs == 0:
        return SprtStats(
            0, 0, 0, 0, 0, list(pentanomial), 0.5, 0.0, 0.0, 0.0, 0.5, 0.0, lower, upper, "running"
        )

    xs = (0.0, 0.25, 0.5, 0.75, 1.0)
    mu = sum(c * x for c, x in zip(pentanomial, xs)) / pairs
    var = sum(c * (x - mu) ** 2 for c, x in zip(pentanomial, xs)) / max(pairs, 1)
    # Use a conservative floor only when sample variance is strictly zero (e.g. all pairs WL)
    # so early 95% CI is never misleadingly reported as ±0.04 Elo.
    eff_var = var if var > 1e-9 else 0.0625 / max(pairs, 1)
    se = math.sqrt(eff_var / pairs)

    elo = score_to_elo(mu)
    elo_lo = score_to_elo(mu - 1.95996398454 * se)
    elo_hi = score_to_elo(mu + 1.95996398454 * se)
    elo_err95 = 0.5 * (elo_hi - elo_lo)

    # Normalized Elo (Fishtest nElo: 800/ln(10) * (mu - 0.5) / sqrt(2 * var))
    nelo = (800.0 / math.log(10.0)) * (mu - 0.5) / math.sqrt(max(2.0 * eff_var, 1e-9))

    # Likelihood of Superiority (LOS)
    z = (mu - 0.5) / max(se, 1e-12)
    los = 0.5 * (1.0 + math.erf(z / math.sqrt(2.0)))

    llr = _pentanomial_max_ll(pentanomial, mu1) - _pentanomial_max_ll(pentanomial, mu0)

    status = "running"
    if llr >= upper:
        status = "H1"
    elif llr <= lower:
        status = "H0"

    return SprtStats(
        pairs=pairs,
        games=games,
        wins=wins,
        draws=draws,
        losses=losses,
        pentanomial=list(pentanomial),
        score=mu,
        elo=elo,
        elo_err95=elo_err95,
        nelo=nelo,
        los=los,
        llr=llr,
        lower_bound=lower,
        upper_bound=upper,
        status=status,
    )
