// LoopDetector.cpp
#include "Llm/LoopDetector.h"
#include <algorithm>
#include <cctype>
#include <vector>

namespace SHam::Llm {

namespace {

// Lowercase, пунктуация → пробел, схлопываем пробелы.
// Это ключ: "I will call!" и "i will call." → "i will call".
// Сохраняем байты >= 0x80 (UTF-8 кириллица) как есть — иначе в C-локали они
// проходят ни isalnum, ни isspace, ни ispunct и молча удаляются, и детектор
// слепнет на русском. \n сохраняем как есть, чтобы checkLineRepeat мог ловить
// повторяющиеся строки (Normalize не должен их схлопывать).
std::string Normalize(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool lastSpace = true;
    for (unsigned char c : s) {
        if (c >= 0x80) {                       // UTF-8 кириллица/символы — как есть
            out += static_cast<char>(c);
            lastSpace = false;
        } else if (std::isalnum(c)) {
            out += static_cast<char>(std::tolower(c));
            lastSpace = false;
        } else if (c == '\n') {                // перенос строки — как есть
            out += '\n';
            lastSpace = false;
        } else if (std::isspace(c) || std::ispunct(c)) {
            if (!lastSpace && !out.empty()) { out += ' '; lastSpace = true; }
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

} // namespace

LoopDetector::LoopDetector(std::size_t window_size)
    : m_window_size(window_size) {}

void LoopDetector::reset() {
    m_buffer.clear();
    m_rawBuffer.clear();
    m_looping = false;
}

void LoopDetector::feed(const std::string& chunk) {
    if (m_looping) return;

    m_rawBuffer += chunk;
    if (m_rawBuffer.size() > m_window_size * 2) {
        m_rawBuffer.erase(0, m_rawBuffer.size() - m_window_size * 2);
    }

    m_buffer += Normalize(chunk);
    if (m_buffer.size() > m_window_size) {
        m_buffer.erase(0, m_buffer.size() - m_window_size);
    }

    if (m_buffer.size() < 160) return;   // слишком мало для анализа

    // 1. Спам одного и того же символа: "aaaaaaaa…"
    if (checkCharSpam())                     { m_looping = true; return; }

    // 2. Блоки разной длины — от средних фраз к длинным абзацам
    if (checkBlockRepeat(  45, 5))           { m_looping = true; return; }
    if (checkBlockRepeat( 100, 3))           { m_looping = true; return; }
    if (checkBlockRepeat( 220, 2))           { m_looping = true; return; }

    // 3. Повтор строк и перефразированных предложений
    if (checkLineRepeat())                   { m_looping = true; return; }

    // 4. Повтор n-грамм из слов (6-8 слов, чтобы не цеплять пути к файлам)
    if (checkWordNgram(6, 5))                { m_looping = true; return; }
    if (checkWordNgram(8, 3))                { m_looping = true; return; }
}


bool LoopDetector::checkCharSpam() const {
    // 20+ одинаковых символов подряд — кроме пробела
    if (m_buffer.size() < 20) return false;
    char c = m_buffer[m_buffer.size() - 1];
    if (c == ' ') return false;
    std::size_t run = 0;
    for (auto it = m_buffer.rbegin(); it != m_buffer.rend() && *it == c; ++it) {
        if (++run >= 20) return true;
    }
    return false;
}

bool LoopDetector::checkBlockRepeat(std::size_t minLen, int minHits) const {
    if (m_buffer.size() < minLen * minHits) return false;

    // Проверяем со сдвигом от конца буфера (0, 16, 32... 80 байт),
    // чтобы не зависеть от того, на какой букве оборвался последний чанк.
    const std::size_t maxShift = std::min<std::size_t>(minLen, 80);
    for (std::size_t shift = 0; shift <= maxShift; shift += 16) {
        if (m_buffer.size() < minLen * minHits + shift) break;
        const std::size_t tailStart = m_buffer.size() - minLen - shift;
        const std::string tail = m_buffer.substr(tailStart, minLen);

        int count = 0;
        std::size_t pos = 0;
        while (pos < tailStart) {
            const auto found = m_buffer.find(tail, pos);
            if (found == std::string::npos || found >= tailStart) break;
            pos = found + std::max<std::size_t>(minLen / 2, 1);
            ++count;
            if (count + 1 >= minHits) return true;
        }
    }
    return false;
}



bool LoopDetector::checkLineRepeat() const {
    std::vector<std::string> lines;
    std::size_t start = 0;
    for (std::size_t i = 0; i < m_buffer.size(); ++i) {
        if (m_buffer[i] == '\n') {
            lines.push_back(m_buffer.substr(start, i - start));
            start = i + 1;
        }
    }
    if (start < m_buffer.size()) lines.push_back(m_buffer.substr(start));

    if (lines.size() < 4) return false;

    const std::size_t from = lines.size() >= 8 ? lines.size() - 8 : 0;
    for (std::size_t i = from; i < lines.size(); ++i) {
        if (lines[i].size() < 12) continue;
        int count = 0;
        for (std::size_t j = from; j < lines.size(); ++j)
            if (lines[j] == lines[i]) ++count;
        if (count >= 3) return true;
    }
    return false;
}

bool LoopDetector::checkWordNgram(std::size_t n, int minHits) const {
    std::vector<std::string> words;
    std::string cur;
    for (char c : m_buffer) {
        if (c == ' ') { if (!cur.empty()) { words.push_back(cur); cur.clear(); } }
        else cur += c;
    }
    if (!cur.empty()) words.push_back(cur);

    if (words.size() < n + 4) return false;

    // Окно последних 120 слов — этого хватает для размышлений.
    const std::size_t start = words.size() >= 120 ? words.size() - 120 : 0;

    // Хвост-эталон
    const std::vector<std::string> tail(words.end() - n, words.end());

    int count = 0;
    for (std::size_t i = start; i + n <= words.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < n; ++j) {
            if (words[i + j] != tail[j]) { match = false; break; }
        }
        if (match) ++count;
        if (count >= minHits) return true;
    }
    return false;
}

} // namespace SHam::Llm