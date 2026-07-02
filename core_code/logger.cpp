// core_code/logger.cpp
#include "logger.hpp"
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <ctime>

Logger::Logger(const std::string& datasetName, const std::string& methodName) {
    std::filesystem::create_directories("logs/" + methodName + "/" + datasetName);
    std::string path = "logs/" + methodName + "/" + datasetName + "/" + datasetName + "_" + timestamp() + ".log";
    file_.open(path);
    if (!file_.is_open())
        throw std::runtime_error("Logger: cannot open " + path);
}

void Logger::log(const std::string& line) {
    file_ << line << "\n";
    file_.flush();
}

void Logger::logResult(const BenchmarkResult& r) {
    file_ << "\n=== SOURCE COST ===\n"
          << "  CPU time      : " << r.source.cpuNs / 1e6 << " ms\n"
          << "  Heap growth   : " << fmtBytes(r.source.totalGlibcGrowth) << "\n"
          << "  RSS growth    : " << fmtBytes(r.source.totalRssGrowth)   << "\n";

    file_ << "\n=== VERIFIER COST ===\n"
          << "  CPU time      : " << r.verifier.cpuNs / 1e6 << " ms\n"
          << "  Heap growth   : " << fmtBytes(r.verifier.totalGlibcGrowth) << "\n"
          << "  RSS growth    : " << fmtBytes(r.verifier.totalRssGrowth)   << "\n";

    file_ << "\n=== COMMUNICATION ===\n"
          << "  Rounds        : " << r.rounds.size() << "\n"
          << "  Total bytes   : " << fmtBytes(r.totalBytesTransferred()) << "\n"
          << "  Per-round breakdown:\n";
    for (const auto& rr : r.rounds) {
        file_ << "    Round " << rr.roundIndex
              << ": src→ver " << fmtBytes(rr.srcToVerBytes)
              << ", ver→src " << fmtBytes(rr.verToSrcBytes) << "\n";
    }

    double negativePredictiveValue = r.trueNegatives + r.falseNegatives > 0
        ? 100.0 * r.trueNegatives / (r.trueNegatives + r.falseNegatives) : 100.0;
    double specificity = r.trueNegatives + r.falsePositives > 0
        ? 100.0 * r.trueNegatives / (r.trueNegatives + r.falsePositives) : 100.0;

    file_ << std::fixed << std::setprecision(1);
    file_ << "\n=== CORRECTNESS ===\n"
          << "  True negatives  : " << r.trueNegatives  << "\n"
          << "  False negatives : " << r.falseNegatives << "\n"
          << "  False positives : " << r.falsePositives << "\n"
          << "  Negative predictive value : " << negativePredictiveValue << "%\n"
          << "  Specificity     : " << specificity    << "%\n";

    if (r.differingKeys.empty()) {
        file_ << "\n  No differing rows reported.\n";
    } else {
        file_ << "\n  Differing rows (" << r.differingKeys.size() << ")\n";
        int count = 0;
        for (const auto& k : r.differingKeys){
            file_ << "    " << k << "\n";
            count = count + 1;
            if (count > 30) break;
        }
    }

    file_.flush();
}

std::string Logger::timestamp() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    std::ostringstream ss;
    ss << std::put_time(&tm, "%Y%m%d_%H%M%S");
    return ss.str();
}

std::string Logger::fmtBytes(std::size_t b) {
    // if (b < 1024)
    return std::to_string(b) + " B";
    // if (b < 1024 * 1024)     return std::to_string(b / 1024) + " KB";
    // return                          std::to_string(b / (1024 * 1024)) + " MB";
}
