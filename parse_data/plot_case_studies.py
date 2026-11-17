import sys, statistics as st
import openpyxl
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
from matplotlib.ticker import FixedLocator, FixedFormatter, LogLocator, NullFormatter

XLSX, OUT = sys.argv[1], sys.argv[2]

# (bench name, label in the paper, colour). Colours are the ones in the published Experiment 2 figure
# (checked against its legend pixels): graph_results.py's PALETTE zipped with its ALGORITHMS *without*
# 'mbt_rlh', the 15-method list that figure was made with. The committed 16-method list shifts
# every colour from merkle_tree onward by one, so COLOR_BY_ALGO there does not reproduce the figure.
GROUPS = [
    [("aggregate", "AGG", "#59894f"), ("checksum", "DIG", "#575300")],                 # T1: no row list
    [("row_level_hashing", "RLH", "#7a3061"), ("hash_table", "HT", "#00a677"),
     ("merkle_tree", "MERKLE", "#d74e00"), ("rbsr", "RBSR", "#ad2290"),
     ("mbt_rlh", "MBT", "#322fd5"),               # assumes the paper's MBT is bench's mbt_rlh
     ("bloom", "BLOOM", "#9b5dd5"), ("xor", "XOR", "#8d443d"),
     ("iblt", "IBLT", "#00a243"), ("riblt", "RIBLT", "#004bcb"),
     ("certainsync_ols", "CS-OLS", "#009bd0")],
]
NOLIST = {"aggregate", "checksum"}            # report only same/different, so no requirement can be met
SCEN = [  # title, sheet, criterion, requirement, recommended method
    ("(a) Scenario A", "A runs", "bytes", "exact", "riblt"),
    ("(b) Scenario B", "B runs", "time",  "exact", "row_level_hashing"),
    ("(c) Scenario C", "C runs", "time",  0.99,    "xor"),
]
TIME_MAX = 30                                 # s; larger values are drawn at the axis edge

wb = openpyxl.load_workbook(XLSX, data_only=True)

def summarize(sheet):
    """Mean over the 4 runs of t_S + t_T (s) and bytes; requirement checks from TP/FP/FN."""
    rows = [r for r in wb[sheet].iter_rows(min_row=2, values_only=True) if r[0]]
    out = {}
    for m in {m for g in GROUPS for m, _, _ in g}:
        rs = [r for r in rows if r[0] == m]
        assert len(rs) == 4, f"{sheet}: {m} has {len(rs)} runs"
        out[m] = dict(time=st.mean((r[2] + r[3]) / 1000 for r in rs),     # t_S, t_T logged in ms
                      bytes=st.mean(r[5] for r in rs),
                      recall=st.mean(r[7] / (r[7] + r[9]) for r in rs),     # TP / (TP + FN)
                      exact=all(r[8] == 0 and r[9] == 0 for r in rs))       # no FP, no FN in any run
    return out

def meets(m, d, req):
    if m in NOLIST: return False
    return d[m]["exact"] if req == "exact" else d[m]["recall"] >= req

def fmt(v, crit):
    if crit == "time": return f"{v:.1f} s"
    for unit, f in (("GB", 1e9), ("MB", 1e6), ("kB", 1e3)):
        if v >= f: return f"{v / f:.3g} {unit}"
    return f"{v:.0f} B"

# rows top to bottom, with a gap between the groups
rows, ypos, y = [], [], 0.0
for g in GROUPS:
    for item in g:
        rows.append(item); ypos.append(-y); y += 1
    y += 0.6

# same text setup as graph_results.py (default font, size 14); at \columnwidth this prints at the same
# scale as the 20-in-wide Experiment 2 figure at \textwidth. Type 42 keeps Type 3 fonts out of the PDF.
plt.rcParams.update({"font.size": 14, "pdf.fonttype": 42})
fig, axes = plt.subplots(1, 3, figsize=(9.5, 5.6), sharey=True)

for ax, (title, sheet, crit, req, pick) in zip(axes, SCEN):
    d = summarize(sheet)
    print(f"\n{title} [{sheet}]  criterion={crit}  requirement={req}  recommended={pick}")
    for m, label, _ in rows:
        print(f"  {label:7s} {m:18s} t_S+t_T={d[m]['time']:8.2f} s  bytes={d[m]['bytes']:15,.1f}  "
              f"recall={d[m]['recall']:.4f}  exact={d[m]['exact']!s:5s}  meets={meets(m, d, req)}")
    pick_color = next(c for m, _, c in rows if m == pick)
    ax.axvline(d[pick][crit], color=pick_color, zorder=1)
    for (m, label, color), yy in zip(rows, ypos):
        ax.axhline(yy, color="#eeeeee", linewidth=0.8, zorder=0)
        v = d[m][crit]
        off = crit == "time" and v > TIME_MAX
        ax.scatter([min(v, TIME_MAX) if crit == "time" else v], [yy],
                   s=150 if m == pick else 80, marker=">" if off else "o",
                   facecolor=color if meets(m, d, req) else "white",
                   edgecolor="black" if m == pick else color,
                   linewidth=1.5, zorder=3, clip_on=False)
        if off:
            ax.text(TIME_MAX - 1.2, yy, f"{v:.0f} s", ha="right", va="center", fontsize=12)
        if m == pick:
            ax.text(v * 5 if crit == "bytes" else v + 1.2, yy, fmt(v, crit),
                    ha="left", va="center", fontsize=12)
    if crit == "bytes":
        ax.set_xscale("log"); ax.set_xlim(1e2, 1e10)
        ax.xaxis.set_major_locator(FixedLocator([1e2, 1e6, 1e10]))
        ax.xaxis.set_major_formatter(FixedFormatter(["100 B", "1 MB", "10 GB"]))
        ax.xaxis.set_minor_locator(LogLocator(base=10, subs=(1.0,), numticks=20))   # a tick per decade
        ax.xaxis.set_minor_formatter(NullFormatter())
        ax.set_xlabel("comm cost")
    else:
        ax.set_xlim(5, TIME_MAX); ax.set_xticks([10, 20, 30])
        ax.set_xlabel("$t_S + t_T$ (s)")
    ax.set_title(title)

axes[0].set_yticks(ypos); axes[0].set_yticklabels([l for _, l, _ in rows])
axes[0].set_ylim(min(ypos) - 0.8, max(ypos) + 0.8)
glyph = dict(linestyle="", marker="o", markersize=9, markeredgewidth=1.5)
fig.legend(handles=[Line2D([], [], markerfacecolor="grey", markeredgecolor="grey", label="meets requirement", **glyph),
                    Line2D([], [], markerfacecolor="white", markeredgecolor="grey", label="fails requirement", **glyph),
                    Line2D([], [], color="grey", label="recommended method")],
           loc="lower center", ncol=3, bbox_to_anchor=(0.53, 0.9), columnspacing=1.5, handletextpad=0.5)
fig.subplots_adjust(top=0.84, wspace=0.2)
fig.savefig(OUT + ".pdf", bbox_inches="tight"); fig.savefig(OUT + ".png", dpi=300, bbox_inches="tight")
