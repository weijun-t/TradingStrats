// Small command-line tool: validate a bars CSV (and optionally a dividends CSV)
// and print a summary plus any warnings.
//   check_data <bars.csv> [dividends.csv]
// Exit code: 0 = valid, 1 = invalid data, 2 = bad usage.
#include <iostream>
#include "data_loader.h"

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "usage: check_data <bars.csv> [dividends.csv]\n";
        return 2;
    }
    try {
        BarsResult r = loadBars(argv[1]);
        std::cout << "bars: " << r.bars.size() << " rows";
        if (!r.bars.empty())
            std::cout << ", " << r.bars.front().date.toString() << " to " << r.bars.back().date.toString();
        std::cout << "\n";

        if (argc == 3) {
            auto divs = loadDividends(argv[2]);
            std::cout << "dividends: " << divs.size() << " rows\n";
        }

        for (const auto& w : r.warnings) std::cout << "WARNING " << w << "\n";
        std::cout << "OK (" << r.warnings.size() << " warnings)\n";
        return 0;
    } catch (const DataError& e) {
        std::cerr << "ERROR " << e.what() << "\n";
        return 1;
    }
}
