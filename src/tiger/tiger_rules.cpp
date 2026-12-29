// Rules that need no SDK and no network. See tiger_reader.h for what they are for.
#include <algorithm>
#include <cctype>
#include <filesystem>
#include "tiger_reader.h"

namespace fs = std::filesystem;

std::string maskAccount(const std::string& account) {
    if (account.size() <= 4) return std::string(account.size(), '*');
    return std::string(account.size() - 4, '*') + account.substr(account.size() - 4);
}

bool looksLikePaperNumber(const std::string& account) {
    return account.size() >= 17 &&
           std::all_of(account.begin(), account.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

static std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

PaperCheck judgePaper(const std::string& configuredAccount,
                      const std::vector<std::pair<std::string, std::string>>& apiAccounts) {
    PaperCheck r;
    if (configuredAccount.empty()) {
        r.reason = "no account number is configured";
        return r;
    }
    if (apiAccounts.empty()) {
        r.reason = "the API returned no account list, so the account type cannot be confirmed";
        return r;
    }
    for (const auto& a : apiAccounts) {
        if (a.first != configuredAccount) continue;
        if (a.second.empty()) {
            r.reason = "the API returned this account without an account type, so it cannot be confirmed";
            return r;
        }
        if (upper(a.second) == "PAPER") {
            r.confirmed = true;
            r.reason = "the API reports accountType = PAPER for the configured account";
        } else {
            r.reason = "the API reports accountType = " + a.second + " (not PAPER) for the configured account";
        }
        return r;
    }
    r.reason = "the configured account is not in the API's account list";
    return r;
}

std::string configLocationProblem(const std::string& propsPath) {
    std::error_code ec;
    fs::path p = fs::absolute(fs::path(propsPath), ec);
    if (ec) return "cannot resolve the path";
    p = p.lexically_normal();
    if (!fs::is_regular_file(p, ec)) return "no such file";
    for (fs::path dir = p.parent_path();; dir = dir.parent_path()) {
        if (fs::exists(dir / ".git", ec))
            return "the file is inside a git repository (" + dir.string() +
                   "). Keep the credentials file outside every repository";
        if (dir == dir.parent_path()) break;
    }
    return "";
}
