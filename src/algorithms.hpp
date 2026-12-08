#pragma once

#include "teaching/ds/seq_list.hpp"

#include <cstddef>
#include <string_view>
#include <utility>

namespace teaching::detail {

// 二分查找的前提是满足 before 的元素连续位于开头。
// 返回第一个不满足 before 的位置，时间复杂度 O(log n)。
template <class Container, class Before>
auto lowerBound(Container& values, Before before) {
    std::size_t first = 0;
    std::size_t last = values.size();
    while (first < last) {
        const auto middle = first + (last - first) / 2;
        if (before(values[middle])) {
            first = middle + 1;
        } else {
            last = middle;
        }
    }
    using Difference = decltype(values.end() - values.begin());
    return first == 0 ? values.begin() : values.begin() + static_cast<Difference>(first);
}

struct MergeStats { std::size_t comparisons = 0, emitted = 0; };

// 相同键保持左表在前，两个下标各只前进一次。
template<class T, class Less>
ds::SeqList<T> mergeSortedLists(const ds::SeqList<T>& left, const ds::SeqList<T>& right,
                               Less less, MergeStats& stats) {
    ds::SeqList<T> result;
    result.reserve(left.size() + right.size());
    std::size_t i = 0, j = 0;
    while (i < left.size() && j < right.size()) {
        ++stats.comparisons;
        if (less(right[j], left[i])) result.push_back(right[j++]);
        else result.push_back(left[i++]);
    }
    while (i < left.size()) result.push_back(left[i++]);
    while (j < right.size()) result.push_back(right[j++]);
    stats.emitted += result.size();
    return result;
}

// 递归排序半开区间 [first, last)，再将两个有序子区间合并到缓冲区。
template <class T, class Less>
void mergeSortRange(ds::SeqList<T>& values, ds::SeqList<T>& buffer,
                    std::size_t first, std::size_t last, const Less& less) {
    if (last - first < 2) {
        return;
    }
    const auto middle = first + (last - first) / 2;
    mergeSortRange(values, buffer, first, middle, less);
    mergeSortRange(values, buffer, middle, last, less);

    auto left = first;
    auto right = middle;
    for (auto out = first; out < last; ++out) {
        // 两侧均有剩余时，只有右侧元素严格更小才先取。同键时先取左侧。
        if (right < last && (left == middle || less(values[right], values[left]))) {
            buffer[out] = std::move(values[right++]);
        } else {
            buffer[out] = std::move(values[left++]);
        }
    }
    for (auto index = first; index < last; ++index) {
        values[index] = std::move(buffer[index]);
    }
}

// 稳定归并排序，时间 O(n log n)，各层递归共用一份 O(n) 的缓冲区。
template <class T, class Less>
void mergeSort(ds::SeqList<T>& values, Less less) {
    ds::SeqList<T> buffer(values.size());
    mergeSortRange(values, buffer, 0, values.size(), less);
}

// KMP 子串匹配。预处理关键词后，可复用同一张前缀表扫描多个名称。
class SubstringMatcher {
public:
    // 关键词必须非空。string_view 借用原字符串，其内容须在匹配期间有效。
    explicit SubstringMatcher(std::string_view pattern)
        : pattern_(pattern), prefix_(pattern.size()) {
        // prefix_[i] 记录截至 i 的模式串片段首尾重合的最长长度，不含整个片段。
        std::size_t matched = 0;
        for (std::size_t index = 1; index < pattern_.size(); ++index) {
            matched = advance(matched, pattern_[index]);
            prefix_[index] = matched;
        }
    }

    bool matches(std::string_view value) const {
        std::size_t matched = 0;
        for (const char character : value) {
            matched = advance(matched, character);
            if (matched == pattern_.size()) {
                return true;
            }
        }
        return false;
    }

private:
    std::size_t advance(std::size_t matched, char character) const {
        // 失配时用前缀表缩短已匹配长度，继续比较当前字符。
        while (matched > 0 && character != pattern_[matched]) {
            matched = prefix_[matched - 1];
        }
        if (character == pattern_[matched]) {
            ++matched;
        }
        return matched;
    }

    std::string_view pattern_;
    ds::SeqList<std::size_t> prefix_;
};

}  // namespace teaching::detail
