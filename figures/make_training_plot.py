"""Figure 3: training convergence of the Masked PPO policy, drawn at its printed size.

Run from any folder:
    python make_training_plot.py <main_step_logs.csv> <output-folder>

Reads the training log and writes fig3_training.pdf (included at its natural size, one CAS
column) and a 600 dpi PNG preview to the output folder.

The log has one row per 1,000 timesteps and runs to 501,000 timesteps: with 2,048 steps per
update, the 245th update ends at 501,760 steps, past the 500,000 training steps listed in the
training configuration table. The figure and the plateau mean cover the configured 500,000
steps, so the overshoot row is left out.

The script also checks the log and prints the values that the text of Section 5.1 cites:
the plateau mean of the reward, its standard deviation, the range of the average round,
the Lagrange multiplier and the constraint violations.
"""
import csv
import os
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
import numpy as np

DATA = sys.argv[1]
OUT = sys.argv[2]
os.makedirs(OUT, exist_ok=True)

COL_W = 3.30         # one CAS column (238.25 pt)
TRAIN_STEPS = 500_000
PLATEAU_START = 50_000
EPISODE_STEPS = 64

plt.rcParams.update({
    "font.family": "serif",
    "font.serif": ["Times New Roman", "STIXGeneral"],
    "mathtext.fontset": "stix",
    "font.size": 8.5,
    "axes.labelsize": 8.5,
    "xtick.labelsize": 8,
    "ytick.labelsize": 8,
    "legend.fontsize": 7.5,
    "axes.spines.top": True,
    "axes.spines.right": True,
    "axes.edgecolor": "black",
    "axes.linewidth": 0.8,
    "xtick.color": "black",
    "ytick.color": "black",
    "xtick.direction": "out",
    "ytick.direction": "out",
    "xtick.major.width": 0.8,
    "ytick.major.width": 0.8,
    "pdf.fonttype": 42,
    "savefig.dpi": 600,
})

# ---------------------------------------------------------------- read and check the log
with open(DATA, newline="") as handle:
    rows = list(csv.DictReader(handle))

COLUMNS = ["timesteps", "recent_episode_reward", "recent_avg_round", "entropy",
           "lambda", "recent_constraint_violations"]
missing = [c for c in COLUMNS if c not in rows[0]]
assert not missing, f"columns missing from the log: {missing}"
log = {c: np.array([float(r[c]) for r in rows]) for c in COLUMNS}
assert all(np.isfinite(v).all() for v in log.values()), "the log holds empty or non-finite cells"

ts = log["timesteps"]
assert np.all(np.diff(ts) > 0), "timesteps are not strictly increasing"
assert ts[-1] >= TRAIN_STEPS, "the log stops before the configured training steps"

keep = ts <= TRAIN_STEPS
ts, reward, avg_round = ts[keep], log["recent_episode_reward"][keep], log["recent_avg_round"][keep]
lam, viol = log["lambda"][keep], log["recent_constraint_violations"][keep]

plateau = ts >= PLATEAU_START
plateau_mean = float(reward[plateau].mean())
plateau_sd = float(reward[plateau].std(ddof=1))

# Window behind the "recent" columns: the smallest number of decisions whose multiple every
# logged average round is (an average over n decisions of integer rounds is a multiple of 1/n).
def window(values, limit=5000):
    for n in range(1, limit):
        if np.all(np.abs(values * n - np.round(values * n)) < 1e-6):
            return n
    return None


win_rest = window(avg_round[1:])
# At the first log, floor(timesteps / 64) episodes are complete; the first average should cover them.
first_decisions = int(ts[0] // EPISODE_STEPS) * EPISODE_STEPS
first_ok = abs(avg_round[0] * first_decisions - round(avg_round[0] * first_decisions)) < 1e-6

# ---------------------------------------------------------------- draw
# One colour and one line style per legend entry, so each line stands apart in colour and in print.
C_REWARD, C_START, C_MEAN = "#1f49ad", "#d62728", "#ff8c00"
LS_START, LS_MEAN = (0, (4.0, 2.0)), (0, (6.0, 1.8, 1.4, 1.8))

fig, ax = plt.subplots(figsize=(COL_W, 2.25))
ax.plot(ts, reward, color=C_REWARD, lw=0.8, zorder=2)
ax.axvline(PLATEAU_START, color=C_START, lw=1.4, ls=LS_START, zorder=3)
ax.axhline(plateau_mean, color=C_MEAN, lw=1.6, ls=LS_MEAN, zorder=4)

ax.set_xlim(0, TRAIN_STEPS)
ticks = np.arange(0, TRAIN_STEPS + 1, 100_000)
ax.set_xticks(ticks)
ax.set_xticklabels([f"{t / 1000:.0f}k" if t else "0" for t in ticks])
ax.set_ylim(8, 21)
ax.set_yticks(np.arange(8, 21, 2))
ax.set_xlabel("Training Timesteps")
ax.set_ylabel("Episode Reward")
ax.grid(axis="y", color="#c4c4c4", lw=0.6, ls="--")
ax.set_axisbelow(True)

handles = [
    Line2D([0], [0], color=C_REWARD, lw=1.6),
    Line2D([0], [0], color=C_START, lw=1.4, ls=LS_START),
    Line2D([0], [0], color=C_MEAN, lw=1.6, ls=LS_MEAN),
]
labels = ["Masked PPO", "Plateau Start", "Plateau Mean"]
leg = ax.legend(handles, labels, loc="lower right", frameon=True, fancybox=True, fontsize=8,
                handlelength=2.8, handletextpad=0.6, borderpad=0.55, labelspacing=0.4)
frame = leg.get_frame()
frame.set_edgecolor("#999999")
frame.set_linewidth(1.0)
frame.set_alpha(1.0)

fig.tight_layout(pad=0.3)
pdf_path = os.path.join(OUT, "fig3_training.pdf")
png_path = os.path.join(OUT, "fig3_training.png")
fig.savefig(pdf_path, bbox_inches="tight", pad_inches=0.02)
fig.savefig(png_path, bbox_inches="tight", pad_inches=0.02)
plt.close(fig)

# ---------------------------------------------------------------- report
print(f"written: {pdf_path}")
print(f"rows plotted: {len(ts)} of {len(rows)} (timesteps {ts[0]:.0f} to {ts[-1]:.0f})")
print(f"first point: {reward[0]:.3f}")
print(f"plateau {PLATEAU_START}-{TRAIN_STEPS}: n = {plateau.sum()}, mean = {plateau_mean:.3f}, "
      f"sd = {plateau_sd:.3f}, min = {reward[plateau].min():.3f}, max = {reward[plateau].max():.3f}")
print(f"plateau mean per step: {plateau_mean / EPISODE_STEPS:.4f}")
print(f"average round on plateau: mean = {avg_round[plateau].mean():.3f}, "
      f"range = {avg_round[plateau].min():.3f}-{avg_round[plateau].max():.3f}")
print(f"lambda: max = {lam.max():.3g}; constraint violations: max = {viol.max():.3g}")
print(f"decisions behind the recent averages: other rows {win_rest} "
      f"({win_rest / EPISODE_STEPS:g} episodes of {EPISODE_STEPS} steps); first row consistent with "
      f"{first_decisions} decisions ({first_decisions // EPISODE_STEPS} complete episodes): {first_ok}")
