#pragma once

#include <string>
#include <iostream>
#include <sstream>

namespace Core {

// Enum for logging levels
enum class LogLevel {
    INFO,
    WARNING,
    ERROR
};

/**
 * @brief Logger class implementing logging functionality.
 * 
 * Follows RAII principles and is designed to be stateless for core components.
 */
class Logger {
public:
    /**
     * @brief Constructor. Initializes the logger.
     * 
     * In a real implementation, this might set up file handlers or stream targets.
     */
    Logger();

    // Deleted copy constructor and assignment operator to enforce stateless/singleton-like behavior if needed, 
    // though the requirement was just stateless components. We keep it simple for now.
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    /**
     * @brief Logs a message at the specified level.
     * 
     * @param level The severity level of the message.
     * @param message The content of the log message.
     */
    void log(LogLevel level, const std::string& message);

    /**
     * @brief Convenience method to log an INFO message.
     * 
     * @param message The content of the log message.
     */
    void info(const std::string& message) {
        log(LogLevel::INFO, message);
    }

    /**
     * @brief Convenience method to log a WARNING message.
     * 
     * @param message The content of the log message.
     */
    void warning(const std::string& message) {
        log(LogLevel::WARNING, message);
    }

    /**
     * @brief Convenience method to log an ERROR message.
     * 
     * @param message The content of the log message.
     */
    void error(const std::string& message) {
        log(LogLevel::ERROR, message);
    }

private:
    /**
     * @brief Helper function to convert LogLevel enum to string.
     * @param level The level to convert.
     * @return std::string The string representation of the level.
     */
    std::string levelToString(LogLevel level) const;
};

} // namespace Core