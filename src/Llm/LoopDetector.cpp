#include "Llm/LoopDetector.h"

namespace SHam::Llm {

LoopDetector::LoopDetector(std::size_t window_size, std::size_t min_repeat_len, int max_repeats)
    : m_window_size(window_size), m_min_repeat_len(min_repeat_len), m_max_repeats(max_repeats) {}

void LoopDetector::reset() {
    m_buffer.clear();
    m_looping = false;
}

void LoopDetector::feed(const std::string& chunk) {
    if (m_looping) return;
    m_buffer += chunk;

    // Держим буфер в рамках окна
    if (m_buffer.size() > m_window_size) {
        m_buffer.erase(0, m_buffer.size() - m_window_size);
    }

    // 1. Проверка на спам одним символом (например, "????????????")
    // Ищем 30 одинаковых символов подряд в конце
    if (m_buffer.size() >= 30) {
        std::string tail = m_buffer.substr(m_buffer.size() - 30);
        bool all_same = true;
        for (char c : tail) {
            if (c != tail[0]) { all_same = false; break; }
        }
        if (all_same) {
            m_looping = true;
            return;
        }
    }

    // 2. Проверка на повторяющиеся блоки текста
    // Ждем, пока накопится достаточно текста для анализа
    if (m_buffer.size() < m_min_repeat_len * m_max_repeats) return;

    // Берем последний кусок текста и ищем его повторы в буфере
    std::string tail = m_buffer.substr(m_buffer.size() - m_min_repeat_len);
    int count = 0;
    std::size_t pos = 0;
    
    while ((pos = m_buffer.find(tail, pos)) != std::string::npos) {
        if (pos < m_buffer.size() - m_min_repeat_len) count++;
        pos += 1;
    }

    // Если нашли >= max_repeats вхождений — это цикл
    if (count >= m_max_repeats - 1) {
        m_looping = true;
    }
}

} // namespace SHam::Llm