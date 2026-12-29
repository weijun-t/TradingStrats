// Tests for the parts of Phase 4 that need no network and no credentials.
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include "tiger/bar_compare.h"
#include "tiger/tiger_reader.h"
#include "test_util.h"

namespace fs = std::filesystem;

static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void accountMasking() {
    SECTION("Account numbers are masked");
    EXPECT(maskAccount("20230101123456789") == "*************6789", "17 digits -> only the last 4 shown");
    EXPECT(maskAccount("123") == "***", "very short number -> fully hidden");
    EXPECT(looksLikePaperNumber("20230101123456789"), "17 digits -> looks like a paper number (hint only)");
    EXPECT(!looksLikePaperNumber("U1234567"), "normal live-style number -> does not");
}

static void paperRule() {
    SECTION("Paper check: confirmed ONLY when the API says PAPER for the configured account");
    using List = std::vector<std::pair<std::string, std::string>>;
    EXPECT(judgePaper("A1", List{{"A1", "PAPER"}}).confirmed, "accountType PAPER -> confirmed");
    EXPECT(judgePaper("A1", List{{"A1", "paper"}}).confirmed, "letter case does not matter");
    EXPECT(!judgePaper("A1", List{{"A1", "STANDARD"}}).confirmed, "STANDARD -> not confirmed");
    EXPECT(!judgePaper("A1", List{{"A1", "GLOBAL"}}).confirmed, "GLOBAL -> not confirmed");
    EXPECT(!judgePaper("A1", List{{"A1", ""}}).confirmed, "empty accountType -> not confirmed");
    EXPECT(!judgePaper("A1", List{}).confirmed, "empty account list -> not confirmed");
    EXPECT(!judgePaper("A1", List{{"A2", "PAPER"}}).confirmed, "a DIFFERENT account being paper does not count");
    EXPECT(!judgePaper("", List{{"", "PAPER"}}).confirmed, "no configured account -> not confirmed");
    // A 17-digit number alone must never be enough.
    EXPECT(!judgePaper("20230101123456789", List{}).confirmed, "17-digit number but no API answer -> not confirmed");
    EXPECT(!judgePaper("A1", List{{"A1", "STANDARD"}}).reason.empty(), "a reason is always given");
}

static void configLocation() {
    SECTION("Credentials file must be outside any git repository");
    fs::path base = fs::temp_directory_path() / "tradingstrats_cfgtest";
    fs::remove_all(base);
    fs::create_directories(base / "safe");
    fs::create_directories(base / "repo" / ".git");
    fs::create_directories(base / "repo" / "sub");
    std::ofstream(base / "safe" / "c.properties") << "x=1\n";
    std::ofstream(base / "repo" / "c.properties") << "x=1\n";
    std::ofstream(base / "repo" / "sub" / "c.properties") << "x=1\n";

    EXPECT(configLocationProblem((base / "safe" / "c.properties").string()).empty(), "file in a plain folder -> accepted");
    EXPECT(!configLocationProblem((base / "repo" / "c.properties").string()).empty(), "file next to .git -> refused");
    EXPECT(!configLocationProblem((base / "repo" / "sub" / "c.properties").string()).empty(),
           "file in a sub-folder of a repo -> refused");
    EXPECT(!configLocationProblem((base / "safe" / "missing.properties").string()).empty(), "missing file -> refused");
    fs::remove_all(base);
}

static Bar bar(int d, double o, double h, double l, double c) {
    Bar b;
    b.date = Date{2021, 1, d};
    b.open = o; b.high = h; b.low = l; b.close = c;
    return b;
}

static void barComparison() {
    SECTION("Comparing two bar series");
    std::vector<Bar> a = {bar(4, 1, 2, 1, 2), bar(5, 2, 3, 2, 4), bar(7, 4, 5, 4, 6)};
    std::vector<Bar> b = {bar(5, 1, 1.5, 1, 2), bar(6, 9, 9, 9, 9), bar(7, 2, 2.5, 2, 3)};
    CompareResult r = compareBars(a, b);
    EXPECT(r.matched.size() == 2, "two dates are in both series");
    EXPECT(r.onlyInA.size() == 1 && r.onlyInA[0].day == 4, "01-04 is only in the first series");
    EXPECT(r.onlyInB.size() == 1 && r.onlyInB[0].day == 6, "01-06 is only in the second series");
    EXPECT(approx(r.minRatio, 2.0) && approx(r.maxRatio, 2.0), "both closes are exactly double -> constant ratio 2");

    std::vector<Bar> c = {bar(5, 1, 1.5, 1, 2), bar(7, 2, 2.5, 2, 4)};
    CompareResult r2 = compareBars(a, c);
    EXPECT(approx(r2.minRatio, 1.5) && approx(r2.maxRatio, 2.0), "ratios 2 and 1.5 -> spread is reported");
    EXPECT(compareBars({}, {}).matched.empty(), "two empty series -> nothing matched, no crash");
}

static void readOnlyGuard() {
    SECTION("The Tiger module cannot place orders (source scan)");
    fs::path dir = fs::path(PROJECT_DIR) / "src";
    std::string all;
    for (const char* f : {"tiger/tiger_reader.cpp", "tiger/tiger_reader.h", "tiger/tiger_rules.cpp",
                          "tiger_check_main.cpp"})
        all += slurp(dir / f);
    EXPECT(all.size() > 1000, "source files were found and read");
    for (const char* word : {"place_order", "cancel_order", "modify_order", "preview_order", "place_forex",
                             "place_option", "transfer_", "exercise", "TradeClient::place", "private_key"}) {
        // Allowed only inside the explanatory comment at the top of tiger_reader.cpp, so scan code
        // by requiring the word not to appear at all.
        EXPECT(all.find(word) == std::string::npos, (std::string("no use of '") + word + "'").c_str());
    }
}

static void secretsIgnored() {
    SECTION("Secrets are git-ignored");
    std::string gi = slurp(fs::path(PROJECT_DIR) / ".gitignore");
    EXPECT(gi.find("tiger_openapi_config.properties") != std::string::npos, ".gitignore lists the config file");
    EXPECT(gi.find("*.pem") != std::string::npos, ".gitignore lists *.pem");
    EXPECT(gi.find("third_party/") != std::string::npos, ".gitignore lists third_party/ (SDK copy)");
}

int main() {
    accountMasking();
    paperRule();
    configLocation();
    barComparison();
    readOnlyGuard();
    secretsIgnored();
    return testutil::finish();
}
