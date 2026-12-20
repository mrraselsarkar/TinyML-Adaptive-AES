"""Analysis of the supplementary timing and energy data and of numbers printed in the paper.

Inputs:
  * Supplementary Tables S1 (timing), S2 (raw energy) and S3 (energy summary);
  * Tables 5, 6 and 7 of the paper (policy comparison, AES alone, KDF profile), typed in below
    exactly as printed in the paper.

Run:
    python multiblock_analysis.py "<folder with the supplementary CSVs>" > multiblock_analysis_output.txt

Sections of the output:
  A. Message period T/N of the energy loop, compute time (S1), duty and delta power.
  B. A pacing model that reproduces all 24 periods.
  C. Welch tests and 95% confidence intervals of the energy differences, Holm correction,
     Mann-Whitney check.
  D. Least squares timing fits, R^2, crossovers and leave-one-size-out crossover ranges.
  E. Least squares energy fits (S3 means) and their crossovers.
  F. Energy estimate independent of the period: delta power times compute time.
  G. Regression of energy per message on period and compute time (24 conditions).
  H. Cross-profile checks (Tables 6 and 7 against S1 and S3).
  I. Consistency of Table 5 with a closed-form reward optimum.
  J. Supply voltage and idle current drift along the rows of S2.
"""
import csv
import itertools
import math
import os
import sys

import numpy as np
from scipy import stats

SUPP = sys.argv[1]

MODES = ["plain_10", "adaptive_cached_7", "adaptive_cached_8", "adaptive_cached_9"]
ROUND = {"plain_10": 10, "adaptive_cached_7": 7, "adaptive_cached_8": 8, "adaptive_cached_9": 9}
SIZES = [1, 4, 16, 32, 64, 128]


def read(name):
    with open(os.path.join(SUPP, name), newline="") as f:
        return list(csv.DictReader(f))


s1 = {(int(r["blocks"]), r["mode"]): r for r in read("Supplementary_Table_S1_Timing.csv")}
s3 = {(int(r["blocks"]), r["mode"]): r for r in read("Supplementary_Table_S3_Energy_Summary.csv")}
s2_rows = read("Supplementary_Table_S2_Energy_Raw.csv")
s2 = {}
for r in s2_rows:
    s2.setdefault((int(r["blocks"]), r["mode"]), []).append(r)


def hdr(t):
    print()
    print("=" * 100)
    print(t)
    print("=" * 100)


# ------------------------------------------------------------------------------------------- A
hdr("A. Message period T/N of the energy loop, compute time from S1, duty, delta current and delta power")
print(f"{'blocks':>6} {'mode':<18} {'t_S1 (us)':>10} {'T/N (us)':>10} {'wait (us)':>10} {'duty %':>7} "
      f"{'dI (mA)':>8} {'V (V)':>7} {'dP (mW)':>8} {'E (uJ)':>9} {'V*dI*T/N':>9}")
period, tcomp, dP_all, E_all = {}, {}, {}, {}
for B in SIZES:
    for m in MODES:
        a = s3[(B, m)]
        t = float(s1[(B, m)]["time_us_per_message"])
        T = float(a["window_s_mean"])
        N = float(a["messages_mean"])
        P = T / N * 1e6
        dI = float(a["delta_mA_mean"])
        V = float(a["voltage_V_mean"])
        dP = V * dI
        E = float(a["energy_uJ_per_message_mean"])
        period[(B, m)], tcomp[(B, m)], dP_all[(B, m)], E_all[(B, m)] = P, t, dP, E
        print(f"{B:>6} {m:<18} {t:10.1f} {P:10.1f} {P - t:10.1f} {100 * t / P:7.1f} "
              f"{dI:8.3f} {V:7.4f} {dP:8.2f} {E:9.3f} {dP * P / 1000:9.3f}")
duties = [100 * tcomp[k] / period[k] for k in period]
dps = list(dP_all.values())
print(f"\nDuty range over the 24 conditions: {min(duties):.1f} to {max(duties):.1f} %")
print(f"Delta power range: {min(dps):.2f} to {max(dps):.2f} mW")
for m in MODES:
    v = [dP_all[(B, m)] for B in SIZES]
    d = [float(s3[(B, m)]['delta_mA_mean']) for B in SIZES]
    print(f"  {m:<18} delta current {min(d):.3f} to {max(d):.3f} mA, delta power {min(v):.2f} to {max(v):.2f} mW")
r_duty = stats.pearsonr([100 * tcomp[k] / period[k] for k in period], [dP_all[k] for k in period])
print(f"Pearson r between duty and delta power over 24 conditions: {r_duty[0]:.3f} (p = {r_duty[1]:.3f})")
for m in MODES:
    du = [100 * tcomp[(B, m)] / period[(B, m)] for B in SIZES]
    dp = [dP_all[(B, m)] for B in SIZES]
    print(f"  {m:<18} duty {min(du):5.1f}..{max(du):5.1f} %, delta power {dp[0]:.2f} (1 block) .. {dp[-1]:.2f} (128 blocks) mW")

print("\nPeriod saving against plain_10, 100*(1 - P_mode/P_plain), and measured energy saving (S3):")
print(f"{'blocks':>6} {'mode':<18} {'period sav %':>12} {'energy sav %':>12} {'time sav %':>10} {'dP ratio':>9}")
for B in SIZES:
    for m in MODES[1:]:
        ps = 100 * (1 - period[(B, m)] / period[(B, "plain_10")])
        es = float(s3[(B, m)]["energy_saving_vs_plain10_pct"])
        ts = float(s1[(B, m)]["time_saving_vs_plain10_pct"])
        print(f"{B:>6} {m:<18} {ps:12.2f} {es:12.2f} {ts:10.2f} {dP_all[(B, m)] / dP_all[(B, 'plain_10')]:9.3f}")

# ------------------------------------------------------------------------------------------- B
hdr("B. Pacing model: period = 500 us * ceil((t_S1 + X) / 500 us). Feasible X")
lo, hi = -1e9, 1e9
for k in period:
    t, P = tcomp[k], round(period[k] / 500.0) * 500.0
    # need P-500 < t + X <= P
    lo = max(lo, P - 500 - t)
    hi = min(hi, P - t)
print(f"All 24 periods are reproduced for X in ({lo:.1f}, {hi:.1f}] us")
grid_dev = max(abs(period[k] - round(period[k] / 500) * 500) for k in period)
print(f"Largest deviation of a measured period from the 500 us grid: {grid_dev:.1f} us")
Xmid = 0.5 * (lo + hi)
ok = all(500 * math.ceil((tcomp[k] + Xmid) / 500) == round(period[k] / 500) * 500 for k in period)
print(f"Check with X = {Xmid:.1f} us: all 24 periods reproduced = {ok}")

# ------------------------------------------------------------------------------------------- C
hdr("C. Energy per message: plain_10 minus cached mode, Welch t-test, 95% CI (n = 5 per group)")
rows_c = []
for B in SIZES:
    xp = np.array([float(r["energy_uJ_per_message"]) for r in s2[(B, "plain_10")]])
    for m in MODES[1:]:
        xa = np.array([float(r["energy_uJ_per_message"]) for r in s2[(B, m)]])
        d = xp.mean() - xa.mean()
        vp, va = xp.var(ddof=1) / len(xp), xa.var(ddof=1) / len(xa)
        se = math.sqrt(vp + va)
        df = (vp + va) ** 2 / (vp ** 2 / (len(xp) - 1) + va ** 2 / (len(xa) - 1))
        tq = stats.t.ppf(0.975, df)
        lo_d, hi_d = d - tq * se, d + tq * se
        p = stats.ttest_ind(xp, xa, equal_var=False).pvalue
        pmw = stats.mannwhitneyu(xp, xa, alternative="two-sided", method="exact").pvalue
        rows_c.append(dict(B=B, m=m, d=d, lo=lo_d, hi=hi_d, p=p, pmw=pmw, df=df,
                           pct=100 * d / xp.mean(), pct_lo=100 * lo_d / xp.mean(),
                           pct_hi=100 * hi_d / xp.mean(), mp=xp.mean(), ma=xa.mean()))
# Holm correction over the 18 Welch tests
order = sorted(range(len(rows_c)), key=lambda i: rows_c[i]["p"])
nt = len(rows_c)
running = 0.0
for rank, i in enumerate(order):
    adj = min(1.0, (nt - rank) * rows_c[i]["p"])
    running = max(running, adj)
    rows_c[i]["p_holm"] = running
order = sorted(range(len(rows_c)), key=lambda i: rows_c[i]["pmw"])
running = 0.0
for rank, i in enumerate(order):
    adj = min(1.0, (nt - rank) * rows_c[i]["pmw"])
    running = max(running, adj)
    rows_c[i]["pmw_holm"] = running
print(f"{'blocks':>6} {'mode':<18} {'plain':>9} {'mode':>9} {'diff uJ':>8} {'95% CI uJ':>18} {'saving %':>8} "
      f"{'95% CI % of plain':>20} {'df':>5} {'p Welch':>9} {'p Holm':>8} {'p MW':>7} {'MW Holm':>7}")
for r in rows_c:
    print(f"{r['B']:>6} {r['m']:<18} {r['mp']:9.3f} {r['ma']:9.3f} {r['d']:8.3f} [{r['lo']:7.3f}, {r['hi']:7.3f}] "
          f"{r['pct']:8.2f} [{r['pct_lo']:7.2f}, {r['pct_hi']:7.2f}] {r['df']:5.1f} {r['p']:9.2e} {r['p_holm']:8.4f} "
          f"{r['pmw']:7.4f} {r['pmw_holm']:7.3f}")
nsig = sum(r["p_holm"] < 0.05 for r in rows_c)
print(f"\nWelch differences significant at 5% after Holm over 18 tests: {nsig} of 18")
print("Not significant after Holm:", [(r["B"], r["m"], round(r["p_holm"], 4)) for r in rows_c if r["p_holm"] >= 0.05])
print(f"Smallest possible two-sided exact Mann-Whitney p with 5 + 5 observations: {2 / math.comb(10, 5):.4f}")
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "energy_welch_ci.csv"), "w", newline="") as f:
    w = csv.writer(f)
    w.writerow(["blocks", "mode", "plain_mean_uJ", "mode_mean_uJ", "diff_uJ", "ci95_lo_uJ", "ci95_hi_uJ",
                "saving_pct", "ci95_lo_pct", "ci95_hi_pct", "welch_df", "p_welch", "p_holm_18",
                "p_mannwhitney_exact", "p_mw_holm_18", "period_us", "compute_us", "delta_power_mW"])
    for r in rows_c:
        k = (r["B"], r["m"])
        w.writerow([r["B"], r["m"], f"{r['mp']:.3f}", f"{r['ma']:.3f}", f"{r['d']:.3f}", f"{r['lo']:.3f}",
                    f"{r['hi']:.3f}", f"{r['pct']:.2f}", f"{r['pct_lo']:.2f}", f"{r['pct_hi']:.2f}",
                    f"{r['df']:.1f}", f"{r['p']:.3g}", f"{r['p_holm']:.4f}", f"{r['pmw']:.4f}",
                    f"{r['pmw_holm']:.4f}", f"{period[k]:.1f}", f"{tcomp[k]:.1f}", f"{dP_all[k]:.3f}"])

# ------------------------------------------------------------------------------------------- D
hdr("D. Timing fits Q_m(B) = a + b B over the six sizes (S1), R^2, crossovers, leave-one-size-out")


def fit(x, y):
    x, y = np.asarray(x, float), np.asarray(y, float)
    b, a = np.polyfit(x, y, 1)
    yhat = a + b * x
    r2 = 1 - ((y - yhat) ** 2).sum() / ((y - y.mean()) ** 2).sum()
    return a, b, r2


tfit = {}
for m in MODES:
    y = [tcomp[(B, m)] for B in SIZES]
    tfit[m] = fit(SIZES, y)
    print(f"{m:<18} a = {tfit[m][0]:8.2f} us, b = {tfit[m][1]:8.3f} us/block, R^2 = {tfit[m][2]:.6f}, "
          f"1 - R^2 = {1 - tfit[m][2]:.2e}")
for m in MODES[1:]:
    a, b, _ = tfit[m]
    a0, b0, _ = tfit["plain_10"]
    bst = (a - a0) / (b0 - b)
    loo = []
    for drop in SIZES:
        keep = [B for B in SIZES if B != drop]
        aa, bb, _ = fit(keep, [tcomp[(B, m)] for B in keep])
        a00, b00, _ = fit(keep, [tcomp[(B, "plain_10")] for B in keep])
        loo.append((drop, (aa - a00) / (b00 - bb)))
    vals = [v for _, v in loo]
    print(f"{m:<18} crossover {bst:6.2f} blocks; leave-one-size-out range {min(vals):6.2f} to {max(vals):6.2f} "
          f"({', '.join(f'drop {d}: {v:.2f}' for d, v in loo)})")
print("Per-round step of the AES-alone times (Table 6):",
      [round(x, 4) for x in np.diff([81.6050, 87.7286, 93.8523, 99.9762])])
b7 = 81.6050 - 7 * 6.1237
print(f"Implied fixed part per block (Table 6): {b7:.2f} us")
print("Per-round step of the fitted multiblock slopes:",
      [round(tfit[MODES[i]][1] - tfit[MODES[i - 1]][1], 3) for i in (2, 3)],
      round(tfit["plain_10"][1] - tfit["adaptive_cached_9"][1], 3))

# ------------------------------------------------------------------------------------------- E
hdr("E. Energy fits on the S3 means, R^2 and crossovers (reported for completeness)")
efit = {}
for m in MODES:
    efit[m] = fit(SIZES, [E_all[(B, m)] for B in SIZES])
    print(f"{m:<18} a = {efit[m][0]:8.3f} uJ, b = {efit[m][1]:7.4f} uJ/block, R^2 = {efit[m][2]:.5f}")
for m in MODES[1:]:
    a, b, _ = efit[m]
    a0, b0, _ = efit["plain_10"]
    print(f"{m:<18} energy crossover {(a - a0) / (b0 - b):6.2f} blocks")
print(f"Slope ratio 7-round/plain energy: {efit['adaptive_cached_7'][1] / efit['plain_10'][1]:.3f}, "
      f"timing: {tfit['adaptive_cached_7'][1] / tfit['plain_10'][1]:.3f}")
pfit = {m: fit(SIZES, [period[(B, m)] for B in SIZES]) for m in MODES}
for m in MODES:
    print(f"Period fit {m:<18} a = {pfit[m][0]:8.1f} us, b = {pfit[m][1]:7.2f} us/block, R^2 = {pfit[m][2]:.5f}")

# ------------------------------------------------------------------------------------------- F
hdr("F. Energy estimate independent of the period: E_busy = V * dI * t_S1 (delta power times compute time)")
print(f"{'blocks':>6} {'mode':<18} {'E_busy uJ':>10} {'saving %':>9} {'time sav %':>10} {'meas. E sav %':>13}")
ebusy = {}
for B in SIZES:
    for m in MODES:
        ebusy[(B, m)] = dP_all[(B, m)] * tcomp[(B, m)] / 1000.0
    for m in MODES:
        s = 100 * (1 - ebusy[(B, m)] / ebusy[(B, "plain_10")])
        print(f"{B:>6} {m:<18} {ebusy[(B, m)]:10.3f} {s:9.2f} {float(s1[(B, m)]['time_saving_vs_plain10_pct']):10.2f} "
              f"{float(s3[(B, m)]['energy_saving_vs_plain10_pct']):13.2f}")
# Busy-time estimate per repetition at 128 blocks, Welch CI of the saving
print("\nBusy-time estimate at 128 blocks per repetition (t_S1 fixed, V and dI per repetition):")
for m in MODES[1:]:
    tp, ta = tcomp[(128, "plain_10")], tcomp[(128, m)]
    xp = np.array([float(r["voltage_V"]) * float(r["delta_mA"]) * tp / 1000 for r in s2[(128, "plain_10")]])
    xa = np.array([float(r["voltage_V"]) * float(r["delta_mA"]) * ta / 1000 for r in s2[(128, m)]])
    d = xp.mean() - xa.mean()
    vp, va = xp.var(ddof=1) / 5, xa.var(ddof=1) / 5
    se = math.sqrt(vp + va)
    df = (vp + va) ** 2 / (vp ** 2 / 4 + va ** 2 / 4)
    tq = stats.t.ppf(0.975, df)
    print(f"  {m:<18} saving {100 * d / xp.mean():6.2f} % [{100 * (d - tq * se) / xp.mean():6.2f}, "
          f"{100 * (d + tq * se) / xp.mean():6.2f}], p = {stats.ttest_ind(xp, xa, equal_var=False).pvalue:.2e}")

# ------------------------------------------------------------------------------------------- G
hdr("G. Regression of energy per message on period and compute time (24 conditions, S3 means)")
y = np.array([E_all[k] for k in period])
P = np.array([period[k] for k in period])
t = np.array([tcomp[k] for k in period])
for name, X in [("period", np.c_[np.ones_like(P), P]),
                ("compute time", np.c_[np.ones_like(t), t]),
                ("period + compute time", np.c_[np.ones_like(P), P, t])]:
    beta, *_ = np.linalg.lstsq(X, y, rcond=None)
    yhat = X @ beta
    r2 = 1 - ((y - yhat) ** 2).sum() / ((y - y.mean()) ** 2).sum()
    rmse = math.sqrt(((y - yhat) ** 2).mean())
    print(f"E ~ {name:<22} R^2 = {r2:.5f}, RMSE = {rmse:6.3f} uJ, coefficients = {np.round(beta, 5)}")
# Same on the 1 to 32 block range, where period and compute time differ most in relative terms
mask = np.array([k[0] <= 32 for k in period])
for name, X in [("period", np.c_[np.ones_like(P), P]), ("compute time", np.c_[np.ones_like(t), t])]:
    Xm, ym = X[mask], y[mask]
    beta, *_ = np.linalg.lstsq(Xm, ym, rcond=None)
    yhat = Xm @ beta
    r2 = 1 - ((ym - yhat) ** 2).sum() / ((ym - ym.mean()) ** 2).sum()
    print(f"1 to 32 blocks, E ~ {name:<13} R^2 = {r2:.4f}")

# ------------------------------------------------------------------------------------------- H
hdr("H. Cross-profile checks (Tables 6 and 7 of the paper against S1 and S3)")
aes = {7: (81.6050, 2.0962), 8: (87.7286, 2.2265), 9: (93.8523, 2.3662), 10: (99.9762, 2.5469)}
for r, (tt, e) in aes.items():
    print(f"AES alone, {r:>2} rounds: energy/time = {1000 * e / tt:6.2f} mW; time reduction vs 10 = "
          f"{100 * (1 - tt / 99.9762):5.2f} %, energy reduction = {100 * (1 - e / 2.5469):5.2f} %")
kdf = {7: (212.465, 651.800, 341.656, 12.7910, 8.4286), 8: (212.533, 657.715, 346.894, 12.9995, 8.3481),
       9: (212.535, 663.517, 353.298, 13.0845, 8.4635), 10: (213.931, 671.115, 359.492, 13.0989, 8.7121)}
for r, (k, td, tc, ed, ec) in kdf.items():
    extra = td - tc - k
    print(f"KDF profile, {r:>2} rounds: derived - cached = {td - tc:7.3f} us, minus KDF time = {extra:6.2f} us; "
          f"time red. {100 * (1 - tc / td):5.2f} %, energy red. {100 * (1 - ec / ed):5.2f} %; "
          f"E/t cached {1000 * ec / tc:5.2f} mW, derived {1000 * ed / td:5.2f} mW")
for r, m in [(7, "adaptive_cached_7"), (8, "adaptive_cached_8"), (9, "adaptive_cached_9")]:
    print(f"One-block cached {r} rounds: KDF profile {kdf[r][2]:.3f} us vs S1 {tcomp[(1, m)]:.3f} us "
          f"(diff {kdf[r][2] - tcomp[(1, m)]:.2f} us); energy {kdf[r][4]:.4f} vs S3 {E_all[(1, m)]:.3f} uJ "
          f"(ratio {E_all[(1, m)] / kdf[r][4]:.3f})")
r1 = E_all[(1, "plain_10")] / 2.5469
pr = period[(1, "plain_10")] / 99.9762
pw = dP_all[(1, "plain_10")] / (1000 * 2.5469 / 99.9762)
print(f"Plain 10 rounds, one block: multiblock {E_all[(1, 'plain_10')]:.3f} uJ vs AES alone 2.5469 uJ, ratio {r1:.3f}; "
      f"period/compute = {pr:.3f}, power ratio = {pw:.3f}, product = {pr * pw:.3f}")
print(f"Multiblock one-block delta power: plain {dP_all[(1, 'plain_10')]:.2f} mW, "
      f"cached 7 {dP_all[(1, 'adaptive_cached_7')]:.2f} mW")

# ------------------------------------------------------------------------------------------- I
hdr("I. Table 5 against the closed-form optimum of the reward R = G(r) - (beta + w_z z) L(r)")
G = {7: 1.0, 8: 2 / 3, 9: 1 / 3, 10: 0.0}
L = {7: 1.000, 8: 0.107, 9: 0.069, 10: 0.0}
alpha, beta, wz = 1.0, 0.3, 1.0


def R(r, z):
    return alpha * G[r] - (beta + wz * z) * L[r]


for z in (0.2, 0.5, 0.7, 0.9):
    vals = {r: R(r, z) for r in (7, 8, 9, 10)}
    print(f"z = {z:.1f}: " + ", ".join(f"R({r}) = {v:+.4f}" for r, v in vals.items()))
    for M in (7, 8, 9, 10):
        best = max((r for r in (7, 8, 9, 10) if r >= M), key=lambda r: vals[r])
        print(f"   minimum M = {M:>2}: reward-optimal round = {best}")
# thresholds
z78 = (G[7] - G[8] - beta * (L[7] - L[8])) / (wz * (L[7] - L[8]))
z89 = (G[8] - G[9] - beta * (L[8] - L[9])) / (wz * (L[8] - L[9]))
z8_10 = (G[8] - beta * L[8]) / (wz * L[8])
z9_10 = (G[9] - beta * L[9]) / (wz * L[9])
print(f"7 beats 8 only for z < {z78:.4f}; 8 beats 9 for z < {z89:.2f}; 8 beats 10 for z < {z8_10:.2f}; "
      f"9 beats 10 for z < {z9_10:.2f}")
table2 = {"Low": [7, 8, 9, 10], "Medium": [8, 8, 9, 10], "High": [9, 9, 10, 10]}
fig4 = {"Low": [8, 8, 9, 10], "Medium": [8, 8, 9, 10], "High": [9, 9, 10, 10]}
print("max(8, M) for the 12 cells of Table 3 :", {k: [max(8, x) for x in v] for k, v in table2.items()})
print("Rounds of the deployed int8 policy     :", fig4)
print("Identical in all 12 cells:", all([max(8, x) for x in table2[k]] == fig4[k] for k in table2))
ppo = dict(R=0.2942, eta=33.92, L=0.0592, r=8.982)
mv = dict(R=0.2902, eta=35.92, L=0.1128, r=8.922)
dr = ppo["r"] - mv["r"]
print(f"Average round difference PPO - minimum-valid = {dr:.3f}")
print(f"Penalty difference minimum-valid - PPO = {mv['L'] - ppo['L']:.4f}; 7->8 swaps predict {dr * (L[7] - L[8]):.4f}")
print(f"Efficiency difference = {mv['eta'] - ppo['eta']:.2f}; 7->8 swaps predict {100 * dr / 3:.2f}")
print(f"Efficiency check eta = 100(10 - r)/3: PPO {100 * (10 - ppo['r']) / 3:.2f}, min-valid {100 * (10 - mv['r']) / 3:.2f}")
# mixture of 7->8 (a) and 8->9 (b) swaps
A = np.array([[1, 1], [L[7] - L[8], L[8] - L[9]]])
sol = np.linalg.solve(A, [dr, mv["L"] - ppo["L"]])
print(f"Share of 7->8 swaps a = {sol[0]:.4f}, share of 8->9 swaps b = {sol[1]:.4f}")
dR = ppo["R"] - mv["R"]
zimp = (dR / dr - (G[8] - G[7]) + beta * (L[8] - L[7])) / (wz * (L[7] - L[8]))
print(f"Reward difference {dR:.4f}; at z = 0.20 the 7->8 swaps would give {dr * (R(8, 0.2) - R(7, 0.2)):.4f}; "
      f"the reported difference implies a mean z of {zimp:.3f} in the swapped steps")
for dRx in (dR - 0.0008, dR + 0.0008):
    for drx in (dr - 0.004, dr + 0.004):
        zz = (dRx / drx - (G[8] - G[7]) + beta * (L[8] - L[7])) / (wz * (L[7] - L[8]))
        print(f"   with dR = {dRx:.4f}, dr = {drx:.3f}: implied z = {zz:.3f}")
print(f"Largest one-step reward with z >= 0.2: {max(R(r, 0.2) for r in G):.4f}; with z = 0: {max(R(r, 0.0) for r in G):.4f}")
print(f"64 x per-step reward: PPO {64 * ppo['R']:.2f}, random-valid {64 * 0.1399:.2f}, minimum-valid {64 * mv['R']:.2f}")
# Penalty scale (128 - log2 C)/(128 - 99) for each round count
for name, c in [("7 rounds, 2^99", 99.0), ("8 rounds, 2^124.9", 124.9), ("9 rounds, 2^126.0", 126.0),
                ("10 rounds, 2^126.1", 126.1)]:
    print(f"(128 - log2 C)/(128 - 99) for {name}: {(128 - c) / (128 - 99):.4f}")
# Cells of Table 3 by number of valid actions
from collections import Counter
cnt = Counter(len([r for r in (7, 8, 9, 10) if r >= M]) for v in table2.values() for M in v)
print("Cells of Table 3 by number of valid actions:", dict(sorted(cnt.items())))

# ------------------------------------------------------------------------------------------- J
hdr("J. Supply voltage and idle current along the rows of S2")
v = [float(r["voltage_V"]) for r in s2_rows]
mono = all(v[i + 1] <= v[i] + 1e-9 for i in range(len(v) - 1))
ups = [(i, v[i], v[i + 1]) for i in range(len(v) - 1) if v[i + 1] > v[i] + 1e-9]
print(f"Voltage from {v[0]:.4f} V to {v[-1]:.4f} V over {len(v)} rows; non-increasing along the rows: {mono}")
print(f"Increases along the rows: {len(ups)}; largest {max((b - a for _, a, b in ups), default=0):.4f} V")
print(f"Relative drop: {100 * (v[0] - v[-1]) / v[0]:.2f} %")
idle = [float(r["idle_mA"]) for r in s2_rows]
print(f"Idle current over all 120 runs: mean {np.mean(idle):.3f} mA, SD {np.std(idle, ddof=1):.3f} mA, "
      f"range {min(idle):.3f} to {max(idle):.3f} mA")
sds = [float(s3[k]["idle_mA_sd"]) for k in s3]
print(f"Within-condition SD of the idle current: {min(sds):.3f} to {max(sds):.3f} mA")
act = {m: [float(s3[(B, m)]["active_mA_mean"]) for B in SIZES] for m in MODES}
for m in MODES:
    print(f"Active current {m:<18}: {min(act[m]):.3f} to {max(act[m]):.3f} mA")
# S3 against S2
mx = 0
for k in s3:
    e = np.array([float(r["energy_uJ_per_message"]) for r in s2[k]])
    mx = max(mx, abs(e.mean() - float(s3[k]["energy_uJ_per_message_mean"])))
print(f"Largest difference between S3 means and means recomputed from S2: {mx:.4f} uJ")
mx = 0
for r in s2_rows:
    e = float(r["voltage_V"]) * float(r["delta_mA"]) / 1000 * float(r["window_s"]) / float(r["messages"]) * 1e6
    mx = max(mx, abs(e - float(r["energy_uJ_per_message"])) / float(r["energy_uJ_per_message"]))
print(f"Largest relative difference between Eq. (energy) and the S2 energy column: {mx:.2e}")
