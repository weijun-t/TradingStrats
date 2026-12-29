#!/usr/bin/env python3
"""Run the pre-registered comparison from DECISION.md and print PASS/FAIL.

20 backtests: 4 instruments x buffers 1..5%, window 2016-01-01..2021-12-31, S$1,000 per trade
(fractional shares), S$2,000 starting cash. NEVER passes --unlock-test.

Every run is logged by the backtester itself to logs/runs.csv. This script reads the results back
from that log (by label), so the table below is exactly what was logged.
"""
import csv
import datetime as dt
import os
import subprocess
import sys

EXE = os.path.join("build", "Debug", "backtest.exe")
RUN_LOG = os.path.join("logs", "runs.csv")
OUT_DIR = "results"
INSTRUMENTS = [("DBS", "D05"), ("OCBC", "O39"), ("UOB", "U11"), ("STI ETF (ES3)", "ES3")]
BUFFERS = [0.01, 0.02, 0.03, 0.04, 0.05]
DECISION_BUFFER = 0.03
TRADE_VALUE, CASH = 1000, 2000

lines = []


def out(text=""):
    print(text)
    lines.append(text)


def main():
    run_id = "cmp-" + dt.datetime.now(dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    os.makedirs(OUT_DIR, exist_ok=True)
    out(f"run id: {run_id}   (no --unlock-test; trade window 2016-01-01..2021-12-31)")

    for name, code in INSTRUMENTS:
        for b in BUFFERS:
            tag = f"{code}_{round(b * 100)}pct"
            cmd = [EXE, "--bars", f"data/{code}_bars.csv", "--dividends", f"data/{code}_dividends.csv",
                   "--buffer", str(b), "--trade-value", str(TRADE_VALUE), "--cash", str(CASH),
                   "--label", f"{run_id} {name} buffer={b}", "--run-log", RUN_LOG,
                   "--trades-out", os.path.join(OUT_DIR, f"trades_{tag}.csv")]
            assert "--unlock-test" not in cmd
            r = subprocess.run(cmd, capture_output=True, text=True)
            with open(os.path.join(OUT_DIR, f"report_{tag}.txt"), "w") as f:
                f.write(r.stdout + r.stderr)
            if r.returncode != 0:
                sys.exit(f"run failed for {name} buffer {b}: {r.stdout}{r.stderr}")

    # Read back exactly what was logged.
    with open(RUN_LOG, newline="") as f:
        rows = [row for row in csv.DictReader(f) if row["label"].startswith(run_id)]
    if len(rows) != len(INSTRUMENTS) * len(BUFFERS):
        sys.exit(f"expected {len(INSTRUMENTS) * len(BUFFERS)} logged runs, found {len(rows)}")
    by = {(r["label"].split(" ", 1)[1].rsplit(" buffer=", 1)[0], float(r["buffer"])): r for r in rows}
    assert all(r["unlock_test"] == "0" for r in rows)

    out(f"\nlogged {len(rows)} runs to {RUN_LOG}; skipped orders in total: "
        f"{sum(int(r['skipped_orders']) for r in rows)}")
    for r in rows:
        if int(r["skipped_orders"]):
            out(f"  SKIPPED ORDERS: {r['label']}: {r['skipped_orders']}")

    hdr = (f"{'':14}{'net P&L':>9}{'realised':>10}{'unreal.':>9}{'divs':>8}{'fees':>8}{'trades':>7}"
           f"{'skip':>5}{'max DD':>9}{'DD/inv':>8}   {'B&H P&L':>9}{'B&H DD':>8}")
    for b in BUFFERS:
        out(f"\n=== buffer {b * 100:.0f}% " + ("  <-- decides the rule" if b == DECISION_BUFFER else ""))
        out(hdr)
        for name, _ in INSTRUMENTS:
            r = by[(name, b)]
            out(f"{name:14}{float(r['net_profit']):9.2f}{float(r['realised']):10.2f}{float(r['unrealised']):9.2f}"
                f"{float(r['dividends']):8.2f}{float(r['fees_paid']):8.2f}{r['closed_trades']:>7}"
                f"{r['skipped_orders']:>5}{float(r['max_drawdown']):9.2f}{float(r['dd_pct_invested']) * 100:7.1f}%"
                f"   {float(r['bh_profit']):9.2f}{float(r['bh_max_drawdown']):8.2f}")
    out("\n(closed trades exclude the open position; DD/inv = max drawdown as % of the most invested in one position;"
        "\n net P&L = realised + unrealised + dividends, open position valued after estimated exit costs)")

    # ---- the pre-registered rule, exactly as written in DECISION.md
    out("\n" + "=" * 70)
    out(f"DECISION RULE at the {DECISION_BUFFER * 100:.0f}% buffer (from DECISION.md)")
    out("=" * 70)
    negative, dd_ok = [], []
    for name, _ in INSTRUMENTS:
        r = by[(name, DECISION_BUFFER)]
        net, dd, bh_dd = float(r["net_profit"]), float(r["max_drawdown"]), float(r["bh_max_drawdown"])
        is_neg = net < 0
        smaller = dd <= bh_dd * 2 / 3
        if is_neg:
            negative.append(name)
        if smaller:
            dd_ok.append(name)
        out(f"  {name:14} net P&L {net:8.2f} ({'NEGATIVE' if is_neg else 'positive'})   "
            f"max DD {dd:7.2f} vs B&H {bh_dd:7.2f}  (limit {bh_dd * 2 / 3:7.2f}) -> "
            f"{'at least 1/3 smaller' if smaller else 'NOT 1/3 smaller'}")
    cond_a = len(negative) < 2
    cond_b = len(dd_ok) >= 3
    out(f"\nCondition A (P&L): negative on {len(negative)} of 4 {negative}; need fewer than 2  ->  "
        f"{'PASS' if cond_a else 'FAIL'}")
    out(f"Condition B (drawdown): at least 1/3 smaller than buy-and-hold on {len(dd_ok)} of 4 {dd_ok}; need 3 or more  ->  "
        f"{'PASS' if cond_b else 'FAIL'}")
    out(f"\nOVERALL: {'KEEP the strategy (both conditions PASS)' if cond_a and cond_b else 'DROP the strategy (a condition FAILED)'}")

    with open(os.path.join(OUT_DIR, f"{run_id}_summary.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
