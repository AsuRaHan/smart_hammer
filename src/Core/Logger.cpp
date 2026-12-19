#include "Logger.h"
#include <iostream>

namespace Core {

Logger::Logger() {
    // Initialization logic (e.g., setting up output streams, file handles)
    // For a stateless stub, this can be empty.
}

std::string Logger::levelToString(LogLevel level) const {
    switch (level) {
        case LogLevel::INFO:
            return "INFO";
        case LogLevel::WARNING:
            return "WARNING";
        case LogLevel::ERROR:
            return "ERROR";
        default:
            return "UNKNOWN";
    }
}

void Logger::log(LogLevel level, const std::string& message) {
    // Stub implementation: print to standard error/output
    std::string levelStr = levelToString(level);
    
    // In a real application, this would write to a file or a dedicated logging service.
    // Using std::cerr for errors/warnings, std::cout for info, or just std::cout for simplicity.
    if (level == LogLevel::ERROR || level == LogLevel::WARNING) {
        std::cerr << "[" << levelStr << "] " << message << std::endl;
    } else {
        std::cout << "[" << levelStr << "] " << message << std::endl;
    }
}

} // namespace Core