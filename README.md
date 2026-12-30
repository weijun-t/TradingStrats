# TradingStrats

Learning how to trade using strategies :)

C++17 / CMake project: a strategy engine, a backtester, a read-only Tiger Brokers client, and a
**paper-only** order sender. Windows (MSVC) is the tested platform.

> **Status:** the 200-day trend strategy was backtested and **dropped** (see `DECISION.md`). The code is kept,
> and the Tiger tools (`tiger_check`, `paper_trader`) are strategy-independent.

## Process for every new strategy

1. **Write the idea and the decision rule first**, in a new file (like `DECISION.md`), before running anything.
2. **Backtest on 2016–2021 only.** Tune and compare there, and nowhere else.
3. **Run 2022+ once.** This is the `--unlock-test` run, and it is logged. Fetch the 2022+ data first (the CSVs stop at 2021). Do not tweak and retest: that uses up the test set.
4. **Paper trade** only if the strategy passes step 3. Paper results are too short to prove skill; use them to check that the machinery works.
5. **Live is a separate, deliberate decision.** This project has no live option on purpose. It is not an automatic next step after paper trading.

## Safety rules

- Paper accounts only. `paper_trader` asks the Tiger API whether the account is `PAPER` before every order and refuses otherwise. There is no live option.
- Dry run by default. Nothing is sent without `--send`.
- Your Tiger credentials file (`tiger_openapi_config.properties`) must live **outside** this repo. The tools refuse a config inside a git repo. Never paste the key anywhere.
- Test data (2022 onward) is locked: the backtester refuses it unless `--unlock-test` is passed, and every use is logged.
- Kill switch: create a file named `KILL_SWITCH` in the repo root to block all orders. Delete it to allow orders again.

How to read the commands below: `<name>` is a placeholder you replace. The values you can use are listed on the lines under the command.

---

## 1. Build

```
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

Executables are placed in `build\Debug\`.

| Part | Needs |
|---|---|
| `check_data`, `backtest`, tests | just CMake and a C++17 compiler |
| `tiger_check`, `paper_trader` | the Tiger SDK, set up once (below). Without it CMake prints "Tiger SDK not set up" and skips them. |

### One-time Tiger SDK setup (Windows x64)

Needs `git` and `vcpkg` on PATH.

```
powershell -ExecutionPolicy Bypass -File tools\setup_tiger_sdk.ps1
```

This creates `third_party/` (git-ignored). Then re-run the two `cmake` build commands above.

### Python tools (optional, for downloading data)

```
pip install -r tools\requirements.txt
```

---

## 2. check_data: validate a price file

```
build\Debug\check_data.exe <bars> [<dividends>]
```
```
<bars>       data\D05_bars.csv
             data\O39_bars.csv
             data\U11_bars.csv
             data\ES3_bars.csv
<dividends>  data\D05_dividends.csv   (optional; same pattern for the others)
```

Exit code: 0 valid, 1 invalid data, 2 bad usage.

---

## 3. backtest: run the strategy on history

```
build\Debug\backtest.exe --bars <bars> --dividends <dividends> --buffer <buffer> --label <label>
```
```
<bars>       data\D05_bars.csv | data\O39_bars.csv | data\U11_bars.csv | data\ES3_bars.csv
<dividends>  data\D05_dividends.csv | data\O39_dividends.csv | data\U11_dividends.csv | data\ES3_dividends.csv
<buffer>     0.01 (1%) | 0.02 | 0.03 | 0.04 | 0.05
<label>      any text; stored in logs\runs.csv to tell runs apart
```

All options (defaults in brackets):

| Option | Meaning |
|---|---|
| `--bars <file>` | price CSV [`data/D05_bars.csv`] |
| `--dividends <file>` | dividend CSV [`data/D05_dividends.csv`] |
| `--window <N>` | days in the moving average [strategy default, 200] |
| `--buffer <x>` | band around the average, e.g. `0.01` = 1% [0.01] |
| `--size <N>` | fixed number of shares per trade [10] |
| `--trade-value <S$>` | trade a fixed S$ amount (fractional shares) instead of `--size`; used for research runs |
| `--slippage <x>` | slippage per side as a fraction, e.g. `0.0005` |
| `--gst <x>` | GST rate on fees, e.g. `0.07` |
| `--cash <S$>` | starting cash |
| `--trade-start <date>` | first trading date, `YYYY-MM-DD` |
| `--trade-end <date>` | last trading date, `YYYY-MM-DD` |
| `--trades-out <file>` | where to write the trade list [`trades.csv`] |
| `--run-log <file>` | run history file [`logs/runs.csv`] |
| `--label <text>` | name for this run in the run log |
| `--unlock-test` | allow 2022+ data. Logged to `logs/unlock_test.log`. Do not use for research. |

Run the whole pre-registered comparison (20 backtests, prints PASS/FAIL from `DECISION.md`):

```
python tools\run_comparison.py
```

---

## 4. tiger_check: read-only look at your Tiger account

Never places, changes or cancels an order.

```
build\Debug\tiger_check.exe --config <path>
```
```
<path>  C:\path\to\tiger_openapi_config.properties   (outside this repo; or set env TIGER_PROPS_PATH and omit --config)
```

Prints the account (and whether it is confirmed PAPER), cash and positions.

Extra options, each added after `--config <path>`:

Contract details (lot size, tick sizes, which order types are offered):

```
build\Debug\tiger_check.exe --config <path> --contract <ticker>
```
```
<ticker>  D05.SI
          O39.SI
          U11.SI
          ES3.SI
```

Daily bars, optionally compared with one of our CSV files:

```
build\Debug\tiger_check.exe --config <path> --symbol <ticker> --from <date> --to <date> [--raw] [--compare <bars>]
```
```
<ticker>  D05.SI | O39.SI | U11.SI | ES3.SI
<date>    YYYY-MM-DD, e.g. 2020-12-28
--raw     unadjusted prices (default is Tiger's forward-adjusted prices)
<bars>    data\D05_bars.csv | data\O39_bars.csv | data\U11_bars.csv | data\ES3_bars.csv
```

Diagnose missing data (permissions, SGX symbol names, a US control stock):

```
build\Debug\tiger_check.exe --config <path> --probe
```

| Option | Meaning |
|---|---|
| `--config <path>` | Tiger properties file (required unless `TIGER_PROPS_PATH` is set) |
| `--symbol`, `--from`, `--to` | fetch daily bars (all three needed together) |
| `--raw` | unadjusted bars |
| `--compare <bars>` | compare fetched bars with a CSV |
| `--contract <ticker>` | show the contract details |
| `--probe` | run the diagnostics |
| `--grab-permission` | take the quote permission from other logins. Only if quotes are refused. |

SGX tickers must end in `.SI`.

---

## 5. paper_trader: paper orders (run once each evening, after 17:30 Singapore time)

Settings live in `paper_trader.conf` (symbols, window, buffer, size, limits, kill-switch file, journal file). Unknown keys are errors.

**Show position and the last 7 days of orders** (works even with the kill switch on):

```
build\Debug\paper_trader.exe --tiger-config <path> --status
```

**Dry run** (the default): checks everything and prints the order it would send. Sends nothing.

```
build\Debug\paper_trader.exe --tiger-config <path>
```

**Send the order** to the paper account:

```
build\Debug\paper_trader.exe --tiger-config <path> --send
```

```
<path>  C:\path\to\tiger_openapi_config.properties   (outside this repo)
```

| Option | Meaning |
|---|---|
| `--tiger-config <path>` | Tiger properties file (required) |
| `--conf <file>` | trader settings [`paper_trader.conf`] |
| `--send` | really submit the order (without it, dry run) |
| `--status` | show position and recent orders, then stop (cannot be combined with `--send`) |

Exit codes: 0 ok, 1 refused or error, 2 bad usage, 3 uncertain (an order was sent but its status could not be confirmed; check with `--status` before doing anything else).

Safeguards: paper check before every order, kill switch, max 10 shares held, max 1 order per day, stale-data and market-still-open checks, and a per-signal tag plus `logs\orders_journal.csv` so the same signal is never sent twice, even after a crash.

Logs are written to `logs\paper_trader.log` (git-ignored).

### Kill switch

```
echo stop > KILL_SWITCH      # block all orders
del KILL_SWITCH              # allow orders again
```

---

## Layout

| Path | What |
|---|---|
| `src/` | strategy, backtester, costs, data loader, trader logic |
| `src/tiger/` | Tiger client (the only code that talks to Tiger; `tiger_orders.cpp` is the only code that can send an order) |
| `tests/` | unit tests (`ctest`) |
| `tools/` | Python data tools, SDK setup script |
| `data/` | price and dividend CSVs |
| `results/`, `logs/` | outputs (`logs/` is git-ignored) |
| `DECISION.md` | the pre-registered decision rule and the outcome |
