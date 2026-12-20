"""Data figures of the paper (Figure 4 and Figure 6), drawn at their printed size.

Run from any folder:
    python make_plots.py <supplementary-data-folder> <output-folder>

Figure 6 plots savings against plain_10: time from S1, energy with 95% Welch intervals from S2,
and the message period (window / messages) from S3. One-block points fall below the common
vertical range and are drawn as triangles at its lower edge.
Figure 4 plots the 12 round selections of the deployed int8 policy reported in Section 5.4.
"""
import csv
import os
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.colors import to_rgb
from matplotlib.lines import Line2D
from matplotlib.patches import Patch, Rectangle
import numpy as np
from scipy import stats

SUPP = sys.argv[1]
OUT = sys.argv[2]
os.makedirs(OUT, exist_ok=True)

COL_W = 3.30   # one CAS column (238.25 pt)
TXT_W = 6.84   # CAS text width (494.5 pt)

plt.rcParams.update({
    "font.family": "serif",
    "font.serif": ["Times New Roman", "STIXGeneral"],
    "mathtext.fontset": "stix",
    "font.size": 8.5,
    "axes.titlesize": 9,
    "axes.titleweight": "normal",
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

# Series colours kept from the authors' figures (fixed identity across panels).
COLOR = {
    "plain_10": "#1f77b4",
    "adaptive_cached_7": "#ff7f0e",
    "adaptive_cached_8": "#2ca02c",
    "adaptive_cached_9": "#d62728",
}
MARKER = {"plain_10": "o", "adaptive_cached_7": "s", "adaptive_cached_8": "^", "adaptive_cached_9": "D"}
LABEL = {
    "plain_10": "Fixed 10-Round AES",
    "adaptive_cached_7": "Cached 7-Round AES",
    "adaptive_cached_8": "Cached 8-Round AES",
    "adaptive_cached_9": "Cached 9-Round AES",
}


def tint(color, share=0.38):
    r, g, b = to_rgb(color)
    return (1 - share + share * r, 1 - share + share * g, 1 - share + share * b)


def frame_legend(leg):
    fr = leg.get_frame()
    fr.set_edgecolor("#999999")
    fr.set_linewidth(1.0)
    fr.set_alpha(1.0)


def grid(ax, axis="y"):
    ax.grid(axis=axis, color="#c4c4c4", lw=0.6, ls="--")
    ax.set_axisbelow(True)


def read(name):
    with open(os.path.join(SUPP, name), newline="") as f:
        return list(csv.DictReader(f))


# ---------------------------------------------------------------- Figure 6
timing = read("Supplementary_Table_S1_Timing.csv")
raw = read("Supplementary_Table_S2_Energy_Raw.csv")
energy = read("Supplementary_Table_S3_Energy_Summary.csv")
blocks = sorted({int(r["blocks"]) for r in timing})
CACHED = ["adaptive_cached_7", "adaptive_cached_8", "adaptive_cached_9"]


def welch_saving(B, mode):
    """Energy saving against plain_10 in percent of the plain mean, with its 95% Welch interval."""
    xp = np.array([float(r["energy_uJ_per_message"]) for r in raw
                   if int(r["blocks"]) == B and r["mode"] == "plain_10"])
    xa = np.array([float(r["energy_uJ_per_message"]) for r in raw
                   if int(r["blocks"]) == B and r["mode"] == mode])
    d = xp.mean() - xa.mean()
    vp, va = xp.var(ddof=1) / len(xp), xa.var(ddof=1) / len(xa)
    df = (vp + va) ** 2 / (vp ** 2 / (len(xp) - 1) + va ** 2 / (len(xa) - 1))
    half = stats.t.ppf(0.975, df) * np.sqrt(vp + va)
    return 100 * d / xp.mean(), 100 * half / xp.mean()


def period_us(B, mode):
    r = next(r for r in energy if int(r["blocks"]) == B and r["mode"] == mode)
    return 1e6 * float(r["window_s_mean"]) / float(r["messages_mean"])


def style_x(ax):
    ax.set_xscale("log", base=2)
    ax.set_xticks(blocks)
    ax.set_xticklabels([str(b) for b in blocks])
    ax.minorticks_off()
    ax.set_xlabel("Payload Size (AES Blocks)")


fig, (ax1, ax2, ax3) = plt.subplots(1, 3, figsize=(TXT_W, 2.45))

YLIM = (-60, 30)                      # common vertical range; one-block points fall below it
DODGE = {"adaptive_cached_7": 0.92, "adaptive_cached_8": 1.0, "adaptive_cached_9": 1.087}
t1 = {(int(r["blocks"]), r["mode"]): float(r["time_us_per_message"]) for r in timing}


def draw(ax, mode, ys, err=None):
    """Plot one series with sideways offsets; points below YLIM are drawn as triangles at the edge."""
    xs = [B * DODGE[mode] for B in blocks]
    inside = [(x, y, e) for x, y, e in zip(xs, ys, err or [0] * len(ys)) if y >= YLIM[0]]
    below = [x for x, y in zip(xs, ys) if y < YLIM[0]]
    ax.plot([x for x, _, _ in inside], [y for _, y, _ in inside], color=COLOR[mode], lw=1.1,
            marker=MARKER[mode], ms=4.0, mfc=COLOR[mode], mec="black", mew=0.5, zorder=3,
            label=LABEL[mode])
    if err:
        ax.errorbar([x for x, _, _ in inside], [y for _, y, _ in inside], yerr=[e for _, _, e in inside],
                    fmt="none", ecolor="black", elinewidth=0.8, capsize=2.4, capthick=0.8, zorder=4)
    if below:
        ax.plot(below, [YLIM[0] + 2.5] * len(below), ls="none", marker="v", ms=4.6,
                mfc=COLOR[mode], mec="black", mew=0.5, zorder=3, clip_on=False)


def finish(ax, ylabel, title):
    ax.axhline(0, color="black", lw=0.8, ls="--", zorder=2)
    style_x(ax)
    ax.set_ylabel(ylabel)
    ax.set_title(title, loc="center")
    ax.set_ylim(*YLIM)
    grid(ax)


for mode in CACHED:
    draw(ax1, mode, [100.0 * (1.0 - t1[(B, mode)] / t1[(B, "plain_10")]) for B in blocks])
finish(ax1, "Time Saving (%)", "(a) Time Saving per Message")

for mode in CACHED:
    vals = [welch_saving(B, mode) for B in blocks]
    draw(ax2, mode, [v[0] for v in vals], [v[1] for v in vals])
finish(ax2, "Energy Saving (%)", "(b) Energy Saving with 95% CI")

for mode in CACHED:
    draw(ax3, mode, [100.0 * (1.0 - period_us(B, mode) / period_us(B, "plain_10")) for B in blocks])
finish(ax3, "Period Saving (%)", "(c) Message Period Saving")

handles, labels = ax1.get_legend_handles_labels()
handles.append(Line2D([0], [0], color="black", lw=0.8, ls="--"))
labels.append("Zero Saving")
leg = fig.legend(handles, labels, loc="lower center", bbox_to_anchor=(0.5, -0.02), ncol=4,
                 frameon=True, fancybox=True, handlelength=2.0, columnspacing=1.2)
frame_legend(leg)
fig.tight_layout(pad=0.3, w_pad=1.0, rect=(0, 0.10, 1, 1))
fig.savefig(os.path.join(OUT, "fig6_multiblock.pdf"), bbox_inches="tight", pad_inches=0.02)
plt.close(fig)

# ---------------------------------------------------------------- Figure 4
# Rounds selected by the deployed int8 policy (Section 4.4); rows: risk, columns: sensitivity class.
selected = [
    [8, 8, 9, 10],    # low risk
    [8, 8, 9, 10],    # medium risk
    [9, 9, 10, 10],   # high risk
]
# Minimum permitted round of the safety mask (Table 2), used to mark choices above the minimum.
minimum = [
    [7, 8, 9, 10],
    [8, 8, 9, 10],
    [9, 9, 10, 10],
]
risks = ["Low", "Medium", "High"]
classes = ["Low (0)", "Normal (1)", "High (2)", "Critical (3)"]
ROUND_COLOR = {7: "#deebf7", 8: "#9ecae1", 9: "#4292c6", 10: "#08519c"}

fig, ax = plt.subplots(figsize=(COL_W, 2.25))
for i, row in enumerate(selected):
    for j, r in enumerate(row):
        ax.add_patch(Rectangle((j, i), 1, 1, facecolor=ROUND_COLOR[r], edgecolor="white", lw=1.2))
        above = r > minimum[i][j]
        if above:
            ax.add_patch(Rectangle((j, i), 1, 1, facecolor="none", edgecolor="#4d4d4d",
                                   hatch="////", lw=0.0))
        ax.text(j + 0.5, i + 0.5, str(r), ha="center", va="center", fontsize=10, zorder=5,
                color="white" if r >= 9 else "black",
                bbox=dict(boxstyle="round,pad=0.18", fc="white", ec="none") if above else None)
ax.set_xlim(0, 4)
ax.set_ylim(3, 0)
ax.set_xticks([j + 0.5 for j in range(4)])
ax.set_xticklabels(classes)
ax.set_yticks([i + 0.5 for i in range(3)])
ax.set_yticklabels(risks)
ax.set_xlabel("Message Sensitivity Class")
ax.set_ylabel("Communication Risk")
handles = [Patch(facecolor=ROUND_COLOR[r], edgecolor="#999999", lw=0.6, label=f"{r} Rounds") for r in (8, 9, 10)]
handles.append(Patch(facecolor="white", edgecolor="#4d4d4d", hatch="////", lw=0.6, label="Above Minimum Round"))
leg = ax.legend(handles=handles, loc="upper center", bbox_to_anchor=(0.5, -0.30), ncol=2,
                frameon=True, fancybox=True, handlelength=1.3, columnspacing=0.8, handletextpad=0.4,
                fontsize=7)
frame_legend(leg)
fig.tight_layout(pad=0.3)
fig.savefig(os.path.join(OUT, "fig4_policy_rounds.pdf"), bbox_inches="tight", pad_inches=0.02)
plt.close(fig)
print("written:", os.path.join(OUT, "fig6_multiblock.pdf"), os.path.join(OUT, "fig4_policy_rounds.pdf"))
