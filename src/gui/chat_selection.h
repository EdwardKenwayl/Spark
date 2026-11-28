#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

namespace spark::ui {

struct ChatSelection {
    using Position = std::pair<size_t, size_t>;
    size_t item = static_cast<size_t>(-1);
    Position anchor{}, cursor{};

    bool HasText() const { return anchor != cursor; }

    std::pair<size_t, size_t> Range(size_t fragment, size_t length) const {
        const auto [first, last] = std::minmax(anchor, cursor);
        if (!HasText() || fragment < first.first || fragment > last.first) return {};
        return {fragment == first.first ? std::min(length, first.second) : 0,
                fragment == last.first ? std::min(length, last.second) : length};
    }

    template <typename Measure>
    static size_t NearestOffset(const std::wstring& text, int x, Measure measure) {
        size_t low = 0, high = text.size();
        while (low < high) {
            const size_t middle = low + (high - low) / 2;
            if (measure(middle) + (measure(middle + 1) - measure(middle)) / 2 < x) low = middle + 1;
            else high = middle;
        }
        // Do not leave a UTF-16 caret inside a surrogate pair.
        if (low > 0 && low < text.size() && text[low] >= 0xDC00 && text[low] <= 0xDFFF &&
            text[low - 1] >= 0xD800 && text[low - 1] <= 0xDBFF) ++low;
        return low;
    }

    template <typename TextAt>
    std::wstring Text(size_t count, TextAt text_at) const {
        std::wstring result;
        if (!HasText()) return result;
        const auto [first, last] = std::minmax(anchor, cursor);
        for (size_t index = first.first; index < count && index <= last.first; ++index) {
            const auto [text, separator] = text_at(index);
            if (index != first.first && separator) result += separator;
            const auto [start, end] = Range(index, text.size());
            result.append(text, start, end - start);
        }
        return result;
    }
};

}  // namespace spark::ui
