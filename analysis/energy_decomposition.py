"""Decomposition of the energy and time savings in the supplementary data.

Inputs: Supplementary Tables S1 (timing), S2 (raw energy) and S3 (energy summary), and the
KDF-profile values of Table 7 of the paper, typed in below exactly as printed in the paper.

Run:
    python energy_decomposition.py "<folder with the supplementary CSVs>" > energy_decomposition_output.txt

Sections:
  K. Factorisation of the energy saving into a period part and a delta-power part (S2, S3).
  L. Direction of the Welch differences that stay significant after Holm, Mann-Whitney bound.
  M. Timing fits: residual range (noise bound), leave-one-size-out shift, single-run differences.
  N. Savings at one block (points clipped in Figure 6) and at four blocks.
  O. Fixed cost and per-block constant of the software AES.
  P. Key-derivation profile: energy over time for derivation per message and cached keys.
  Q. Busy-time estimate as the product of the time ratio and the delta-power ratio.
"""
import csv
import math
import os
import sys

import numpy as np
from scipy import stats

SUPP = sys.argv[1]
MODES = ["plain_10", "adaptive_cached_7", "adaptive_cached_8", "adaptive_cached_9"]
CACHED = MODES[1:]
SIZES = [1, 4, 16, 32, 64, 128]


def read(name):
    with open(os.path.join(SUPP, name), newline="") as f:
        return list(csv.DictReader(f))


s1 = {(int(r["blocks"]), r["mode"]): float(r["time_us_per_message"]) for r in read("Supplementary_Table_S1_Timing.csv")}
s3 = {(int(r["blocks"]), r["mode"]): r for r in read("Supplementary_Table_S3_Energy_Summary.csv")}
s2 = {}
for r in read("Supplementary_Table_S2_Energy_Raw.csv"):
    s2.setdefault((int(r["blocks"]), r["mode"]), []).append(r)


def hdr(t):
    print()
    print("=" * 100)
    print(t)
    print("=" * 100)


def period_us(B, m):
    a = s3[(B, m)]
    return 1e6 * float(a["window_s_mean"]) / float(a["messages_mean"])


def dpow(B, m):
    """Mean over repetitions of V * (I_active - I_idle), in mW."""
    return np.mean([float(r["voltage_V"]) * float(r["delta_mA"]) for r in s2[(B, m)]])


def energy(B, m):
    return np.array([float(r["energy_uJ_per_message"]) for r in s2[(B, m)]])


# ------------------------------------------------------------------------------------------- K
hdr("K. Energy ratio = period ratio x delta-power ratio (cached mode against plain_10)")
print(f"{'blocks':>6} {'mode':<18} {'E ratio':>8} {'P ratio':>8} {'dP ratio':>9} {'product':>8} "
      f"{'E sav %':>8} {'P sav %':>8} {'dP sav %':>9} {'time sav %':>10}")
dpr_all = []
for B in SIZES:
    for m in CACHED:
        er = energy(B, m).mean() / energy(B, "plain_10").mean()
        pr = period_us(B, m) / period_us(B, "plain_10")
        dr = dpow(B, m) / dpow(B, "plain_10")
        ts = 100 * (1 - s1[(B, m)] / s1[(B, "plain_10")])
        dpr_all.append(dr)
        print(f"{B:>6} {m:<18} {er:8.4f} {pr:8.4f} {dr:9.4f} {pr * dr:8.4f} "
              f"{100 * (1 - er):8.2f} {100 * (1 - pr):8.2f} {100 * (1 - dr):9.2f} {ts:10.2f}")
print(f"\nDelta-power ratio of the cached modes over all sizes: {min(dpr_all):.3f} to {max(dpr_all):.3f}")
print("At 128 blocks, share of the energy saving (in log terms) carried by the delta-power part:")
for m in CACHED:
    er = energy(128, m).mean() / energy(128, "plain_10").mean()
    dr = dpow(128, m) / dpow(128, "plain_10")
    ts = 1 - s1[(128, m)] / s1[(128, "plain_10")]
    print(f"  {m:<18} log share {math.log(dr) / math.log(er):.2f}; energy saving minus time saving "
          f"{100 * (1 - er) - 100 * ts:.2f} points")
# How much the period adds beyond the time saving, against the delta-power part.
print("At 128 blocks, period saving minus time saving, and delta-power saving (points):")
for m in CACHED:
    ps = 100 * (1 - period_us(128, m) / period_us(128, "plain_10"))
    ts = 100 * (1 - s1[(128, m)] / s1[(128, "plain_10")])
    dps = 100 * (1 - dpow(128, m) / dpow(128, "plain_10"))
    print(f"  {m:<18} period - time {ps - ts:+.2f}; delta-power saving {dps:.2f}")

# ------------------------------------------------------------------------------------------- L
hdr("L. Welch tests (plain minus cached), Holm over 18; direction of the significant differences")
rows = []
for B in SIZES:
    xp = energy(B, "plain_10")
    for m in CACHED:
        xa = energy(B, m)
        p = stats.ttest_ind(xp, xa, equal_var=False).pvalue
        rows.append([B, m, xp.mean() - xa.mean(), p])
order = sorted(range(len(rows)), key=lambda i: rows[i][3])
run = 0.0
for k, i in enumerate(order):
    run = max(run, min(1.0, (len(rows) - k) * rows[i][3]))
    rows[i].append(run)
sig = [r for r in rows if r[4] < 0.05]
print(f"Significant after Holm: {len(sig)} of {len(rows)}")
print("  cached mode used less energy :", [(r[0], r[1]) for r in sig if r[2] > 0])
print("  cached mode used more energy :", [(r[0], r[1]) for r in sig if r[2] < 0])
print("  not significant              :", [(r[0], r[1], round(r[4], 4)) for r in rows if r[4] >= 0.05])
pmin = 2 / math.comb(10, 5)
print(f"Smallest exact two-sided Mann-Whitney p for 5 + 5 observations: {pmin:.4f}; "
      f"after Holm over 18 tests at best: {min(1, 18 * pmin):.3f}")

# ------------------------------------------------------------------------------------------- M
hdr("M. Timing fits: residuals, leave-one-size-out crossover shift, single-run differences")
x = np.array(SIZES, float)
fits = {}
for m in MODES:
    y = np.array([s1[(B, m)] for B in SIZES])
    b, a = np.polyfit(x, y, 1)
    res = y - (a + b * x)
    fits[m] = (a, b)
    print(f"{m:<18} a = {a:8.3f} us, b = {b:8.4f} us/block, residuals {res.min():+.3f} to {res.max():+.3f} us, "
          f"largest |residual| {np.abs(res).max():.3f} us")
for m in CACHED:
    a, b = fits[m]
    a10, b10 = fits["plain_10"]
    full = (a - a10) / (b10 - b)
    shifts = []
    for drop in range(len(SIZES)):
        keep = [i for i in range(len(SIZES)) if i != drop]
        ym = np.array([s1[(SIZES[i], m)] for i in keep])
        yp = np.array([s1[(SIZES[i], "plain_10")] for i in keep])
        bm, am = np.polyfit(x[keep], ym, 1)
        bp, ap = np.polyfit(x[keep], yp, 1)
        shifts.append(abs((am - ap) / (bp - bm) - full))
    print(f"{m:<18} crossover {full:.3f} blocks, largest leave-one-out shift {max(shifts):.4f} blocks")
print("Time saving at each size, single run of 1000 messages (positive = cached faster):")
for m in CACHED:
    print(f"  {m:<18}", ", ".join(f"{B}: {100 * (1 - s1[(B, m)] / s1[(B, 'plain_10')]):+.2f}%" for B in SIZES))
print("Time difference in us (plain minus cached) at each size, against the largest fit residual of 0.781 us:")
for m in CACHED:
    print(f"  {m:<18}", ", ".join(f"{B}: {s1[(B, 'plain_10')] - s1[(B, m)]:+.1f}" for B in SIZES))

# ------------------------------------------------------------------------------------------- N
hdr("N. Savings at one block (clipped in Figure 6) and at four blocks")
for B in (1, 4):
    for m in CACHED:
        ts = 100 * (1 - s1[(B, m)] / s1[(B, "plain_10")])
        es = 100 * (1 - energy(B, m).mean() / energy(B, "plain_10").mean())
        ps = 100 * (1 - period_us(B, m) / period_us(B, "plain_10"))
        print(f"{B:>3} blocks {m:<18} time {ts:8.2f} %, energy {es:7.2f} %, period {ps:8.2f} %")

# ------------------------------------------------------------------------------------------- O
hdr("O. Fixed cost and per-block constant of the software AES")
t_aes = {7: 81.6050, 8: 87.7286, 9: 93.8523, 10: 99.9762}   # Table 6 of the paper
r = np.array(sorted(t_aes), float)
tt = np.array([t_aes[k] for k in sorted(t_aes)])
step, const = np.polyfit(r, tt, 1)
print(f"Table 6: time per block = {const:.3f} us + {step:.4f} us x rounds")
print(f"Round-dependent share of the 10-round block time: {100 * 10 * step / t_aes[10]:.1f} %")
print(f"Fitted multiblock intercepts of the cached modes: "
      + ", ".join(f"{fits[m][0]:.2f}" for m in CACHED) + " us (upper bound on state, inference, mask, lookup)")

# ------------------------------------------------------------------------------------------- P
hdr("P. Key-derivation profile (Table 7 of the paper): energy over time")
kdf = {7: (651.800, 341.656, 12.7910, 8.4286), 8: (657.715, 346.894, 12.9995, 8.3481),
       9: (663.517, 353.298, 13.0845, 8.4635), 10: (671.115, 359.492, 13.0989, 8.7121)}
for k, (td, tc, ed, ec) in kdf.items():
    print(f"{k:>2} rounds: derived {1000 * ed / td:6.2f} mW, cached {1000 * ec / tc:6.2f} mW; "
          f"time reduction {100 * (1 - tc / td):6.2f} %, energy reduction {100 * (1 - ec / ed):6.2f} %")
# One-block cached time of Table 7 minus that of S1, the observed offset between runs.
print("One-block cached time, Table 7 minus Supplementary Table S1 (us):")
for k in (7, 8, 9):
    print(f"  {k} rounds: {kdf[k][1] - s1[(1, f'adaptive_cached_{k}')]:.2f}")

# ------------------------------------------------------------------------------------------- Q
hdr("Q. Busy-time estimate at 128 blocks against (time ratio) x (delta-power ratio)")
for m in CACHED:
    tr = s1[(128, m)] / s1[(128, "plain_10")]
    dr = dpow(128, m) / dpow(128, "plain_10")
    print(f"{m:<18} 100(1 - tr*dr) = {100 * (1 - tr * dr):.2f} %")
