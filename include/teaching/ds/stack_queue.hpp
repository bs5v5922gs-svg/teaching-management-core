#pragma once

// ADT (D,R,P)：D 为 T 元素，R 为 LIFO / FIFO / 双端次序，P 为压入、弹出与端点访问。
// 端点操作 O(1)（动态栈尾插摊销 O(1)），共享栈与环队列存储 O(容量)。
#include "linked_list.hpp"
#include "seq_list.hpp"

#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace teaching::ds {

struct QueueStats { std::size_t pushed = 0, popped = 0; };

template<class T>
class Stack {
public:
    bool empty() const noexcept { return items_.empty(); }
    std::size_t size() const noexcept { return items_.size(); }
    SequenceStats stats() const noexcept { return items_.stats(); }
    T& top() { return items_.back(); }
    const T& top() const { return items_.back(); }
    void push(T value) { items_.push_back(std::move(value)); }
    void pop() { items_.pop_back(); }
private:
    SeqList<T> items_;
};

template<class T>
class LinkedStack {
    struct Node {
        explicit Node(T value) : value(std::move(value)) {}
        T value;
        std::unique_ptr<Node> next;
    };
public:
    LinkedStack() = default;
    LinkedStack(const LinkedStack& other) {
        Stack<const T*> values;
        for (auto* node = other.head_.get(); node; node = node->next.get()) values.push(&node->value);
        LinkedStack pending;
        while (!values.empty()) {
            pending.push(*values.top());
            values.pop();
        }
        swap(pending);
    }
    LinkedStack(LinkedStack&& other) noexcept { swap(other); }
    LinkedStack& operator=(LinkedStack other) noexcept { swap(other); return *this; }
    ~LinkedStack() { while (head_) pop(); }
    void swap(LinkedStack& other) noexcept {
        head_.swap(other.head_);
        std::swap(size_, other.size_);
        std::swap(stats_, other.stats_);
    }
    bool empty() const noexcept { return !head_; }
    std::size_t size() const noexcept { return size_; }
    QueueStats stats() const noexcept { return stats_; }
    const T& top() const {
        if (empty()) throw std::out_of_range("linked stack is empty");
        return head_->value;
    }
    void push(T value) {
        auto node = std::make_unique<Node>(std::move(value));
        node->next = std::move(head_);
        head_ = std::move(node);
        ++size_;
        ++stats_.pushed;
    }
    void pop() {
        if (empty()) throw std::out_of_range("linked stack is empty");
        auto node = std::move(head_);
        head_ = std::move(node->next);
        --size_;
        ++stats_.popped;
    }
private:
    std::unique_ptr<Node> head_;
    std::size_t size_ = 0;
    QueueStats stats_;
};

template<class T>
class SharedStack {
public:
    explicit SharedStack(std::size_t capacity = 64) : cells_(capacity) {}
    SharedStack(const SharedStack&) = default;
    SharedStack(SharedStack&& other) noexcept { swap(other); }
    SharedStack& operator=(SharedStack other) noexcept { swap(other); return *this; }
    ~SharedStack() = default;
    void swap(SharedStack& other) noexcept {
        cells_.swap(other.cells_);
        std::swap(left_, other.left_);
        std::swap(right_, other.right_);
        std::swap(stats_, other.stats_);
    }
    std::size_t leftSize() const noexcept { return left_; }
    std::size_t rightSize() const noexcept { return right_; }
    std::size_t remaining() const noexcept { return cells_.size() - left_ - right_; }
    QueueStats stats() const noexcept { return stats_; }
    const T& leftTop() const { return read(left_, left_ - 1); }
    const T& rightTop() const { return read(right_, cells_.size() - right_); }
    void pushLeft(T value) {
        requireCapacity();
        cells_[left_].emplace(std::move(value));
        ++left_;
        ++stats_.pushed;
    }
    void pushRight(T value) {
        requireCapacity();
        cells_[cells_.size() - right_ - 1].emplace(std::move(value));
        ++right_;
        ++stats_.pushed;
    }
    void popLeft() { pop(left_, left_ - 1); }
    void popRight() { pop(right_, cells_.size() - right_); }
    void clearRight() { while (right_) popRight(); }
    void discardOldestLeft() {
        if (!left_) throw std::out_of_range("shared stack side is empty");
        for (std::size_t i = 1; i < left_; ++i) cells_[i - 1] = std::move(cells_[i]);
        popLeft();
    }
private:
    SeqList<std::optional<T>> cells_;
    std::size_t left_ = 0, right_ = 0;
    QueueStats stats_;
    void requireCapacity() const {
        if (!remaining()) throw std::overflow_error("shared stack is full");
    }
    const T& read(std::size_t depth, std::size_t index) const {
        if (!depth) throw std::out_of_range("shared stack side is empty");
        return *cells_[index];
    }
    void pop(std::size_t& depth, std::size_t index) {
        read(depth, index);
        cells_[index].reset();
        --depth;
        ++stats_.popped;
    }
};

template<class T>
class CircularQueue {
public:
    explicit CircularQueue(std::size_t capacity) : cells_(slotCount(capacity)) {}
    CircularQueue(const CircularQueue&) = default;
    CircularQueue(CircularQueue&& other) noexcept { swap(other); }
    CircularQueue& operator=(CircularQueue other) noexcept { swap(other); return *this; }
    ~CircularQueue() = default;
    void swap(CircularQueue& other) noexcept {
        cells_.swap(other.cells_);
        std::swap(front_, other.front_);
        std::swap(rear_, other.rear_);
        std::swap(stats_, other.stats_);
    }
    bool empty() const noexcept { return front_ == rear_; }
    bool full() const noexcept { return cells_.empty() || (rear_ + 1) % cells_.size() == front_; }
    std::size_t size() const noexcept {
        return cells_.empty() ? 0 : (rear_ - front_ + cells_.size()) % cells_.size();
    }
    std::size_t frontIndex() const noexcept { return front_; }
    std::size_t rearIndex() const noexcept { return rear_; }
    QueueStats stats() const noexcept { return stats_; }
    const T& front() const {
        if (empty()) throw std::out_of_range("circular queue is empty");
        return *cells_[front_];
    }
    void push(T value) {
        if (full()) throw std::overflow_error("circular queue is full");
        cells_[rear_].emplace(std::move(value));
        rear_ = (rear_ + 1) % cells_.size();
        ++stats_.pushed;
    }
    void pop() {
        front();
        cells_[front_].reset();
        front_ = (front_ + 1) % cells_.size();
        ++stats_.popped;
    }
private:
    SeqList<std::optional<T>> cells_;
    std::size_t front_ = 0, rear_ = 0;
    QueueStats stats_;
    static std::size_t slotCount(std::size_t capacity) {
        if (capacity > std::numeric_limits<std::size_t>::max() / 2) throw std::length_error("queue capacity");
        return capacity + 1;
    }
};

template<class T>
class Deque {
public:
    bool empty() const noexcept { return items_.empty(); }
    std::size_t size() const noexcept { return items_.size(); }
    LinkStats stats() const noexcept { return items_.stats(); }
    T& front() { return items_.front(); }
    const T& front() const { return items_.front(); }
    T& back() { return items_.back(); }
    const T& back() const { return items_.back(); }
    void push_front(T value) { items_.push_front(std::move(value)); }
    void push_back(T value) { items_.push_back(std::move(value)); }
    void pop_front() { items_.pop_front(); }
    void pop_back() { items_.pop_back(); }
private:
    DoublyLinkedList<T> items_;
};

}  // namespace teaching::ds
