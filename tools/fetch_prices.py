#!/usr/bin/env python3
"""Download real daily SGX bars + dividends for one ticker and save them in our CSV format.
(Default D05.SI = DBS. Use --ticker O39.SI etc. for others; files are named <code>_bars.csv.)

Order of attempts (as requested):
  1. tigeropen SDK  -> only PROBED here (see probe_tiger for why it cannot be used as-is)
  2. Yahoo Finance via yfinance (ticker D05.SI)

Rules this script enforces:
  * Dates are hard-limited to 2015-01-01 .. 2021-12-31. Nothing later is requested.
  * Prices: split/bonus adjusted, NOT dividend adjusted (auto_adjust=False, "Close" column).
  * It NEVER fills gaps, interpolates, or invents data. If anything is missing or the
    download fails, it prints the problem and exits non-zero WITHOUT writing files.

Usage:
  python tools/fetch_prices.py                         # Tiger skipped, Yahoo used
  python tools/fetch_prices.py --tiger-config <path>   # probe Tiger first (path to the
                                                    # properties file or its folder)
"""
import argparse
import datetime as dt
import hashlib
import os
import sys

START = dt.date(2015, 1, 1)
END = dt.date(2021, 12, 31)  # inclusive. 2022+ is the locked test set: never fetched.
YAHOO_TICKER = "D05.SI"  # overridden by --ticker
SYMBOL = "D05"            # Tiger-style code, derived from the ticker


def die(msg):
    print(f"ERROR: {msg}", file=sys.stderr)
    sys.exit(1)


# ---------------------------------------------------------------- Tiger (probe only)
def probe_tiger(config_path):
    """Try the official SDK. Returns True only if Tiger can supply what we need.

    Method names below come from reading tigeropen/quote/quote_client.py (v3.5.9):
      QuoteClient.get_bars(symbols, period, begin_time, end_time, right, limit, ...)
      QuoteClient.get_corporate_split(symbols, market, begin_date, end_date)
      QuoteClient.get_corporate_dividend(symbols, market, begin_date, end_date)
    get_bars `right` is QuoteRight.BR (forward-adjusted) or QuoteRight.NR (raw).
    Neither is "split-adjusted but not dividend-adjusted"; we would have to build that
    ourselves from NR bars + the split endpoint, and the docs list that endpoint for
    US/HK/CN only. So we probe SG support and report; we do not silently guess.
    """
    try:
        from tigeropen.common.consts import BarPeriod, Market, QuoteRight
        from tigeropen.quote.quote_client import QuoteClient
        from tigeropen.tiger_open_config import TigerOpenClientConfig
    except ImportError as e:
        print(f"[tiger] SDK not importable ({e}); skipping.")
        return False
    try:
        cfg = TigerOpenClientConfig(props_path=config_path)  # never print cfg: holds the key
        client = QuoteClient(cfg)
        bars = client.get_bars([SYMBOL], period=BarPeriod.DAY, begin_time="2021-12-01",
                               end_time="2021-12-31", right=QuoteRight.NR, limit=30)
        n = 0 if bars is None else len(bars)
        print(f"[tiger] get_bars({SYMBOL}, NR) returned {n} rows")
        if n == 0:
            print("[tiger] no SGX history returned (likely no SG quote permission). Falling back.")
            return False
        client.get_corporate_split([SYMBOL], Market.SG, "2015-01-01", "2021-12-31")
        client.get_corporate_dividend([SYMBOL], Market.SG, "2015-01-01", "2021-12-31")
        print("[tiger] SG corporate-action endpoints answered, but an EMPTY split table cannot be "
              "told apart from 'unsupported market', so the adjustment can't be verified. "
              "Falling back to Yahoo, which I can verify.")
        return False
    except Exception as e:  # SDK raises ApiException etc.; report class + message only
        print(f"[tiger] unavailable: {type(e).__name__}: {e}")
        return False


# ---------------------------------------------------------------- Yahoo download
def download_yahoo():
    import yfinance as yf

    # yfinance's `end` is exclusive, so end+1 day gives 2021-12-31 inclusive.
    end_exclusive = (END + dt.timedelta(days=1)).isoformat()
    t = yf.Ticker(YAHOO_TICKER)
    # auto_adjust=False keeps "Close" = split-adjusted only, and adds "Adj Close" (which
    # ALSO has dividends removed). We use "Close" and keep "Adj Close" just to verify.
    df = t.history(start=START.isoformat(), end=end_exclusive, interval="1d",
                   auto_adjust=False, actions=True)
    if df is None or df.empty:
        die("Yahoo returned no rows.")
    # Yahoo stamps each bar at midnight Singapore time. Drop the tz label but KEEP the local
    # wall-clock date. (tz_convert(None) would convert to UTC and shift every date back a day.)
    if df.index.tz is not None:
        df.index = df.index.tz_localize(None)
    df.index = df.index.normalize()
    weekend = df.index[df.index.dayofweek >= 5]
    if len(weekend):
        die(f"{len(weekend)} bars fall on a Saturday/Sunday (first: {weekend[0].date()}). "
            "SGX is closed then, so dates are wrong. Nothing written.")
    df = df[(df.index.date >= START) & (df.index.date <= END)]  # belt and braces
    return df


def verify_adjustment(df):
    """Prove Close is split-adjusted but NOT dividend-adjusted.

    Yahoo's Adj Close = Close * (dividend adjustment factor). On each ex-dividend date D
    with previous close P, the factor ratio AdjClose/Close must drop by (1 - div/P).
    If "Close" were already dividend-adjusted, that ratio would stay flat. So we check
    the ratio steps against the dividends. We also check Close shows no jump at splits.
    """
    ratio = df["Adj Close"] / df["Close"]
    divs = df[df["Dividends"] > 0]
    ok, bad = 0, []
    dates = list(df.index)
    for d, row in divs.iterrows():
        i = dates.index(d)
        if i == 0:
            continue
        prev_close = df["Close"].iloc[i - 1]
        # Adj/Close grows toward 1.0 over time (older prices are adjusted down more), so
        # stepping forward across an ex-date the ratio multiplies by 1/(1 - div/prev_close).
        expected = 1 / (1 - row["Dividends"] / prev_close)
        actual = ratio.iloc[i] / ratio.iloc[i - 1]
        if abs(actual - expected) < 0.0002:
            ok += 1
        else:
            bad.append((d.date(), round(expected, 5), round(actual, 5)))
    print(f"\n[verify] dividend steps: {ok}/{ok + len(bad)} ex-dates match "
          f"AdjClose/Close ratio step of 1/(1 - div/prev_close) within 0.02%")
    for b in bad:
        print(f"[verify]   mismatch {b[0]}: expected {b[1]}, actual {b[2]}")

    # If Close were dividend-adjusted, the Adj/Close ratio would be constant. It is not:
    print(f"[verify] AdjClose/Close ratio ranges {ratio.min():.4f} .. {ratio.max():.4f} "
          f"(a constant 1.0 would mean Close is already dividend-adjusted)")

    splits = df[df["Stock Splits"] > 0]
    print(f"[verify] split events in window: {len(splits)}")
    for d, row in splits.iterrows():
        i = dates.index(d)
        move = df["Close"].iloc[i] / df["Close"].iloc[i - 1] - 1 if i else float("nan")
        print(f"[verify]   {d.date()} ratio {row['Stock Splits']}, Close move across it {move:+.1%} "
              f"(should be small if prices are split-adjusted)")
    return not bad and ratio.min() < 0.9999


def check_share_basis(df, tick):
    """Find the constant factor F such that Close*F lands on SGX's S$0.01 tick grid.

    Yahoo applies bonus issues silently (its split table stays empty), so prices come back
    scaled, e.g. by 1/1.1 after a 1-for-10 bonus. If one F puts EVERY OHLC value (and every
    dividend) back on whole cents, the whole history was scaled by that single constant,
    i.e. a clean bonus/split adjustment with nothing else mixed in.
    Returns F, or None if no candidate fits.
    """
    candidates = [1.0, 1.1, 1.2, 1.25, 1.5, 2.0, 3.0, 4.0, 5.0, 10.0, 0.5, 0.1]
    cols = df[["Open", "High", "Low", "Close"]]
    for f in candidates:
        steps = cols * f / tick
        price_ok = ((steps - steps.round()).abs() < 0.06).all(axis=None)
        d = df.loc[df["Dividends"] > 0, "Dividends"] * f / (tick / 10)   # dividends can be a tenth of a tick
        div_ok = ((d - d.round()).abs() < 0.06).all()
        if price_ok and div_ok:
            print(f"[verify] all {len(df)} bars and {len(d)} dividends land on the tick grid  "
                  f"when multiplied by {f}  -> prices are the raw SGX prices divided by {f}")
            return f
    print("[verify] no constant factor puts the prices on the 1-cent grid")
    return None


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


def main():
    global YAHOO_TICKER, SYMBOL
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tiger-config", help="Tiger properties file/folder (kept OUTSIDE the repo)")
    ap.add_argument("--out-dir", default="data")
    ap.add_argument("--tick", type=float, default=0.01,
                    help="price tick size of this instrument in S$ (stocks 0.01; the STI ETF quotes in 0.001)")
    ap.add_argument("--ticker", default=YAHOO_TICKER, help="Yahoo ticker, e.g. O39.SI")
    args = ap.parse_args()
    YAHOO_TICKER = args.ticker
    SYMBOL = YAHOO_TICKER.split(".")[0]

    # ---- 1. Tiger first
    if args.tiger_config or os.environ.get("TIGEROPEN_PROPS_PATH"):
        probe_tiger(args.tiger_config or os.environ["TIGEROPEN_PROPS_PATH"])
    else:
        print("[tiger] skipped: no --tiger-config given and TIGEROPEN_PROPS_PATH not set.")

    # ---- 2. Yahoo
    print(f"[yahoo] downloading {YAHOO_TICKER} {START} .. {END}")
    try:
        df = download_yahoo()
    except Exception as e:
        die(f"Yahoo download failed ({type(e).__name__}: {e}). Nothing written; no fake data used.")

    ohlc = ["Open", "High", "Low", "Close"]
    missing = df[ohlc + ["Adj Close"]].isna().sum()
    print("\nmissing values per column:", dict(missing))
    if missing.sum() > 0:
        print(df[df[ohlc].isna().any(axis=1)])
        die("missing OHLC values found. NOT filling or dropping them silently; nothing written.")

    # Yahoo pads some days with a placeholder bar: volume 0 and open=high=low=close (the
    # previous close repeated). That is not a real observation, so we DROP it (never fill).
    # If such a row carried a dividend or split we stop instead, so nothing real is lost.
    flat = (df["Volume"] == 0) & (df["Open"] == df["High"]) & (df["High"] == df["Low"])         & (df["Low"] == df["Close"])
    if (df.loc[flat, ["Dividends", "Stock Splits"]] > 0).any(axis=None):
        die("a placeholder bar carries a dividend/split; inspect by hand. Nothing written.")
    dropped = [d.date().isoformat() for d in df.index[flat]]
    df = df[~flat]

    adjustment_ok = verify_adjustment(df)
    if not adjustment_ok:
        die("adjustment check failed (see [verify] lines). Nothing written.")

    factor = check_share_basis(df, args.tick)
    if factor is None:
        die("prices are not a clean constant rescale of SGX tick prices. Nothing written.")

    zero_vol = int((df["Volume"] == 0).sum())  # should now be 0
    print(f"\ndropped {len(dropped)} placeholder bars (volume 0, flat OHLC): {', '.join(dropped) or 'none'}")

    # ---- summary
    print(f"\nrows: {len(df)}")
    print(f"first date: {df.index[0].date()}   last date: {df.index[-1].date()}")
    print(f"zero-volume rows (kept, just flagged): {zero_vol}")
    moves = (df["Close"] / df["Close"].shift(1) - 1).dropna()
    top = moves.abs().sort_values(ascending=False).head(5).index
    print("\n5 largest daily close-to-close moves (check these by hand):")
    for d in top:
        i = list(df.index).index(d)
        print(f"  {d.date()}  {df['Close'].iloc[i-1]:.4f} -> {df['Close'].iloc[i]:.4f}  ({moves[d]:+.2%})")

    # ---- write (temp file then rename, so a crash never leaves a half file)
    os.makedirs(args.out_dir, exist_ok=True)
    bars_path = os.path.join(args.out_dir, f"{SYMBOL}_bars.csv")
    divs_path = os.path.join(args.out_dir, f"{SYMBOL}_dividends.csv")
    out = df[ohlc].round(4)
    out.index = out.index.strftime("%Y-%m-%d")
    out.index.name = "date"
    out.columns = ["open", "high", "low", "close"]
    out.to_csv(bars_path + ".tmp", lineterminator="\n")

    dv = df.loc[df["Dividends"] > 0, "Dividends"].round(6).to_frame("amount")
    dv.index = dv.index.strftime("%Y-%m-%d")
    dv.index.name = "date"
    dv.to_csv(divs_path + ".tmp", lineterminator="\n")
    os.replace(bars_path + ".tmp", bars_path)
    os.replace(divs_path + ".tmp", divs_path)

    import yfinance
    meta = os.path.join(args.out_dir, f"{SYMBOL}_source.txt")
    with open(meta, "w") as f:
        f.write(f"source: Yahoo Finance via yfinance {yfinance.__version__}, ticker {YAHOO_TICKER}\n"
                f"retrieved_utc: {dt.datetime.now(dt.timezone.utc).isoformat(timespec='seconds')}\n"
                f"range: {START} .. {END}\n"
                f"prices: split-adjusted, NOT dividend-adjusted (Yahoo 'Close', auto_adjust=False)\n"
                f"dropped_placeholder_bars: {', '.join(dropped) or 'none'}\n"
                f"share_basis: raw SGX price = csv price x {factor}" + (" (Yahoo applied a bonus-issue adjustment)" if factor != 1.0 else " (prices are raw: no split or bonus adjustment was applied)") + f"\n"
                f"dividends: ex-dividend date, per share, same share basis as prices\n"
                f"bars_sha256: {sha256(bars_path)}\ndividends_sha256: {sha256(divs_path)}\n")
    print(f"\nwrote {bars_path} ({len(out)} rows), {divs_path} ({len(dv)} rows), {meta}")


if __name__ == "__main__":
    main()
