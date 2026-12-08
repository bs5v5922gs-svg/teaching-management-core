#pragma once

// ADT (D,R,P)：D 为 T 元素，R 为连续下标次序，P 为访问、插删和容量管理。
// 随机访问 O(1)，尾插摊销 O(1)，中间插删 O(n)，存储 O(n)。
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace teaching::ds {

struct SequenceStats { std::size_t relocations = 0; };

template<class T>
class SeqList {
public:
    using value_type = T;
    using iterator = T*;
    using const_iterator = const T*;

    SeqList() noexcept = default;
    explicit SeqList(std::size_t count) {
        SeqList pending;
        pending.resize(count);
        swap(pending);
    }
    SeqList(std::size_t count, const T& value) {
        SeqList pending;
        pending.reserve(count);
        for (std::size_t i = 0; i < count; ++i) pending.push_back(value);
        swap(pending);
    }
    SeqList(std::initializer_list<T> items) : SeqList(items.begin(), items.end()) {}
    template<class Iterator, std::enable_if_t<!std::is_integral_v<Iterator>, int> = 0>
    SeqList(Iterator first, Iterator last) {
        SeqList pending;
        for (; first != last; ++first) pending.emplace_back(*first);
        swap(pending);
    }
    SeqList(const SeqList& other) {
        SeqList pending;
        pending.reserve(other.size_);
        for (const auto& value : other) pending.push_back(value);
        swap(pending);
    }
    SeqList(SeqList&& other) noexcept { swap(other); }
    SeqList& operator=(const SeqList& other) {
        if (this != &other) {
            SeqList copy(other);
            swap(copy);
        }
        return *this;
    }
    SeqList& operator=(SeqList&& other) noexcept {
        if (this != &other) {
            release();
            swap(other);
        }
        return *this;
    }
    ~SeqList() { release(); }

    void swap(SeqList& other) noexcept {
        std::swap(data_, other.data_);
        std::swap(size_, other.size_);
        std::swap(capacity_, other.capacity_);
        std::swap(stats_, other.stats_);
    }
    std::size_t size() const noexcept { return size_; }
    std::size_t capacity() const noexcept { return capacity_; }
    bool empty() const noexcept { return size_ == 0; }
    SequenceStats stats() const noexcept { return stats_; }
    iterator begin() noexcept { return data_; }
    const_iterator begin() const noexcept { return data_; }
    iterator end() noexcept { return size_ ? data_ + size_ : data_; }
    const_iterator end() const noexcept { return size_ ? data_ + size_ : data_; }
    T& operator[](std::size_t index) noexcept { return data_[index]; }
    const T& operator[](std::size_t index) const noexcept { return data_[index]; }
    T& at(std::size_t index) {
        if (index >= size_) throw std::out_of_range("SeqList index");
        return data_[index];
    }
    const T& at(std::size_t index) const {
        if (index >= size_) throw std::out_of_range("SeqList index");
        return data_[index];
    }
    T& front() { return at(0); }
    const T& front() const { return at(0); }
    T& back() { return at(size_ - 1); }
    const T& back() const { return at(size_ - 1); }

    void clear() noexcept { while (size_) Traits::destroy(allocator_, data_ + --size_); }
    void reserve(std::size_t capacity) {
        if (capacity <= capacity_) return;
        SeqList pending;
        pending.allocate(capacity);
        for (auto& value : *this) pending.construct(std::move_if_noexcept(value));
        pending.stats_.relocations = stats_.relocations + size_;
        swap(pending);
    }
    void resize(std::size_t count) {
        if (count < size_) {
            while (count < size_) pop_back();
            return;
        }
        const auto initial = size_;
        reserve(count);
        try {
            while (size_ < count) construct();
        } catch (...) {
            while (size_ > initial) pop_back();
            throw;
        }
    }

    template<class... Args>
    T& emplace_back(Args&&... args) {
        if (size_ < capacity_) return construct(std::forward<Args>(args)...);
        // 实参可能引用表中元素，先在旧缓冲区仍有效时构造新值。
        T value(std::forward<Args>(args)...);
        reserve(growth());
        return construct(std::move_if_noexcept(value));
    }
    void push_back(const T& value) { emplace_back(value); }
    void push_back(T&& value) { emplace_back(std::move(value)); }
    void pop_back() {
        if (empty()) throw std::out_of_range("SeqList is empty");
        Traits::destroy(allocator_, data_ + --size_);
    }
    iterator insert(const_iterator position, const T& value) { return insertValue(position, value); }
    iterator insert(const_iterator position, T&& value) { return insertValue(position, std::move(value)); }
    iterator erase(const_iterator position) { return erase(position, position + 1); }
    iterator erase(const_iterator first, const_iterator last) {
        if (first == last) return first == end() ? end() : data_ + (first - data_);
        const auto index = static_cast<std::size_t>(first - data_);
        const auto count = static_cast<std::size_t>(last - first);
        for (auto i = index; i < size_ - count; ++i) {
            data_[i] = std::move(data_[i + count]);
            ++stats_.relocations;
        }
        for (std::size_t i = 0; i < count; ++i) pop_back();
        return data_ + index;
    }

    friend bool operator==(const SeqList& a, const SeqList& b) {
        if (a.size_ != b.size_) return false;
        for (std::size_t i = 0; i < a.size_; ++i) {
            if (!(a[i] == b[i])) return false;
        }
        return true;
    }
    friend bool operator!=(const SeqList& a, const SeqList& b) { return !(a == b); }

private:
    using Traits = std::allocator_traits<std::allocator<T>>;
    std::allocator<T> allocator_;
    T* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t capacity_ = 0;
    SequenceStats stats_;

    void allocate(std::size_t capacity) {
        if (capacity > Traits::max_size(allocator_)) throw std::length_error("SeqList capacity");
        data_ = Traits::allocate(allocator_, capacity);
        capacity_ = capacity;
    }
    std::size_t growth() const {
        const auto limit = Traits::max_size(allocator_);
        if (capacity_ >= limit) throw std::length_error("SeqList capacity");
        if (!capacity_) return 1;
        return capacity_ <= limit / 2 ? capacity_ * 2 : limit;
    }
    void release() noexcept {
        clear();
        if (data_) Traits::deallocate(allocator_, data_, capacity_);
        data_ = nullptr;
        capacity_ = 0;
        stats_ = {};
    }

    template<class... Args>
    T& construct(Args&&... args) {
        Traits::construct(allocator_, data_ + size_, std::forward<Args>(args)...);
        return data_[size_++];
    }
    template<class U>
    iterator insertValue(const_iterator position, U&& source) {
        const auto index = position == end() ? size_ : static_cast<std::size_t>(position - data_);
        if (index == size_) return &emplace_back(std::forward<U>(source));
        T value(std::forward<U>(source));
        if constexpr (std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>) {
            if (size_ == capacity_) reserve(growth());
            construct(std::move(back()));
            for (auto i = size_ - 2; i > index; --i) data_[i] = std::move(data_[i - 1]);
            data_[index] = std::move(value);
            stats_.relocations += size_ - index - 1;
        } else {
            SeqList pending;
            pending.allocate(size_ == capacity_ ? growth() : capacity_);
            for (std::size_t i = 0; i < index; ++i) pending.construct(std::move_if_noexcept(data_[i]));
            pending.construct(std::move_if_noexcept(value));
            for (std::size_t i = index; i < size_; ++i) pending.construct(std::move_if_noexcept(data_[i]));
            pending.stats_.relocations = stats_.relocations + size_;
            swap(pending);
        }
        return data_ + index;
    }
};

}  // namespace teaching::ds
