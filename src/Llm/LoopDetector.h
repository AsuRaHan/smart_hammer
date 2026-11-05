#pragma once
#include <string>
#include <cstddef>

namespace SHam::Llm {

class LoopDetector {
public:
    // window_size увеличили до 8000, чтобы влезали длинные блоки размышлений
    // min_repeat_len = 80, чтобы не триггериться на короткие фразы
    LoopDetector(std::size_t window_size = 8000, std::size_t min_repeat_len = 80, int max_repeats = 3);

    void reset();
    void feed(const std::string& chunk);
    bool is_looping() const { return m_looping; }

private:
    std::string m_buffer;
    std::size_t m_window_size;
    std::size_t m_min_repeat_len;
    int m_max_repeats;
    bool m_looping = false;
};

} // namespace SHam::Llm