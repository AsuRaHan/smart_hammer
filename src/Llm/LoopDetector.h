// LoopDetector.h
#pragma once
#include <string>
#include <cstddef>

namespace SHam::Llm {

class LoopDetector {
public:
    // window — сколько символов держим в буфере
    explicit LoopDetector(std::size_t window_size = 4000);

    void reset();
    void feed(const std::string& chunk);
    bool is_looping() const { return m_looping; }

private:
    bool checkCharSpam()                                   const;
    bool checkBlockRepeat(std::size_t minLen, int minHits) const;
    bool checkLineRepeat()                                 const;
    bool checkWordNgram(std::size_t n, int minHits)        const;

    std::string m_buffer;        // нормализованный буфер
    std::string m_rawBuffer;     // для диагностики
    std::size_t m_window_size;
    bool        m_looping = false;
};

} // namespace SHam::Llm