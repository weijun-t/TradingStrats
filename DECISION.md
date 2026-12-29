# Decision rule (written before any multi-instrument run)

Written: 2026-12-29, before fetching OCBC/UOB/ETF data and before running any of the
comparison backtests below. Do not edit after the results are seen.

## The rule (verbatim)

> At the 3% buffer, drop the strategy if total P&L after costs is negative on 2
> or more of the 4 instruments, OR if max drawdown is not at least one-third
> smaller than buy-and-hold's on at least 3 of the 4.

Two conditions are printed, each as PASS or FAIL:

- **Condition A (P&L):** PASS if total P&L after costs is negative on FEWER than 2 of the 4 instruments.
- **Condition B (drawdown):** PASS if the strategy's max drawdown is at least one-third smaller than
  buy-and-hold's on AT LEAST 3 of the 4 instruments.

The strategy is dropped if either condition is FAIL. It is kept only if both are PASS.
Only the 3% buffer decides this. Other buffers (1, 2, 4, 5%) are shown for information and
must not be used to change the decision.

## Instruments (fixed now, no substitution after seeing results)

| Name | Yahoo ticker |
|---|---|
| DBS | D05.SI (already downloaded) |
| OCBC | O39.SI |
| UOB | U11.SI |
| STI ETF | ES3.SI (SPDR Straits Times Index ETF) |

If a file fails the real-data checks, I report the failure and ask. I do not swap in another
instrument or loosen a check without telling you and recording it here.

## Research setup (research runs only, not how real orders will be sized)

- Window 2016-01-01 to 2021-12-31, with 2015 used only as warm-up. `--unlock-test` is NOT used.
- Strategy: 200-day simple average, buffer as listed, long only, fill at the next open.
- Position size: a fixed S$1,000 per trade on every instrument. Fractional shares allowed, lot sizes ignored.
- Starting cash S$2,000. Buy-and-hold invests S$1,000 on the first trading day.
- Costs: slippage 0.05% each way, the standard fee schedule, GST 7%, same for every instrument.
- Prices are split/bonus-adjusted but not dividend-adjusted, as for DBS.

## Definitions fixed in advance

- **Total P&L after costs** = realised P&L + unrealised P&L + dividends. An open position at the end is
  valued at the final close minus estimated exit costs (slippage and fees). Entry fees are included.
- **Max drawdown** = the largest peak-to-trough fall of daily equity (cash + shares x close), in S$.
  Strategy and buy-and-hold are compared in S$.
- **"At least one-third smaller"** means: strategy drawdown <= (2/3) x buy-and-hold drawdown.

## Addendum 1 (2026-12-29, still before any comparison run): OCBC row

The C++ loader rejected `data/O39_bars.csv` at 2020-12-31: close 10.21 is above the day's high
10.17. That check ("open/close inside [low, high]") was stricter than the original spec, which
only required high >= low. The user says Yahoo's value is the correct one for that bar, and the
backtester only reads open and close. Decision: keep the row unchanged and make this one check a
WARNING (printed on every run) instead of an error. `high < low` and non-positive prices remain
hard errors. No other data was altered.

Open question, not resolved: Tiger shows different numbers for that bar (C 7.324, H 7.404). The
scale differs, and so does the shape (Tiger high above close, Yahoo high below close), so it is not
just a price-adjustment factor. To compare properly, fetch Tiger bars with `right=NR` (raw, unadjusted)
in Stage 4.

## Addendum 2: price tick for the ETF

The price-basis check assumed a S$0.01 tick and wrongly reported ES3.SI as "scaled by 10". ES3
quotes in S$0.001 steps. The check now takes `--tick` (ES3 uses 0.001) and finds factor 1.0 (raw
prices). Re-running DBS with the changed script gave byte-identical files.

## Addendum 3 (2026-12-29, after the comparison run): correction to Addendum 1

Addendum 1 said the user considered Yahoo's value for the OCBC 2020-12-31 bar "correct". That was a
misreading. The user's position is: the bar is WRONG (a high cannot be below the close), but the values
are to be kept exactly as downloaded. So:

- `data/O39_bars.csv` row 2020-12-31 (open 10.1, high 10.17, low 10.06, close 10.21) is known to be
  inconsistent. It is unchanged, and the loader still prints a warning for it on every run.
- It is not known which field is wrong, the high or the close. The backtester reads the close (and the
  next open), so the OCBC results carry that uncertainty. The 20 comparison runs and the decision
  outcome were produced with the row as is and are not re-run.

## Addendum 4 (2026-12-30): outcome recorded
The rule's result was DROP (condition B failed: 2 of 4 instruments met the drawdown limit, 3 needed).
The user accepted the result. The strategy code, tests and results stay in the repo unchanged. It is
simply not carried forward. Phase 4 (Tiger read-only) and Phase 5 (paper orders) are built so that any
strategy can use them; they do not depend on this one.

## Addendum 5 (2026-12-30): OCBC 2020-12-31 checked against Tiger (raw bars, O39.SI)
Tiger's raw daily bars for 2020-12-28..2021-01-05 match `data/O39_bars.csv` on every open, high, low
and close for all 6 dates EXCEPT the 2020-12-31 close: Tiger 10.06, CSV 10.21. Tiger's close sits inside
its own high/low range (10.06..10.17); the CSV's 10.21 does not, and it equals the 2020-12-30 close.
So the wrong field in the CSV is the close (it looks like the previous day's close repeated). The user's
instruction stands: the CSV is NOT changed, and the OCBC results above were produced with 10.21.
