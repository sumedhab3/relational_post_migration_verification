// core_code/logger.hpp
#pragma once
#include <fstream>
#include <string>
#include "result.hpp"

/// Writes benchmark results for one dataset run to a dedicated log file.
/// Each Logger instance owns exactly one file:
///   logs/<datasetName>_YYYYMMDD_HHMMSS.log
/// The logs/ directory is created automatically if it does not exist.
class Logger {
public:
    /// Opens the log file.  Throws std::runtime_error if the file cannot be created.
    explicit Logger(const std::string& datasetName, const std::string& methodName);

    /// Writes the full formatted result block (costs, communication,
    /// correctness, and the list of differing row keys) to the log file.
    void logResult(const BenchmarkResult& r);

    /// Writes a single raw line (newline appended automatically).
    void log(const std::string& line);

private:
    std::ofstream file_;

    static std::string timestamp();
    static std::string fmtBytes(std::size_t b);
};
