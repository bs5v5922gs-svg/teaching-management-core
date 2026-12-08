#pragma once

// ADT (D,R,P)：D 为结点，R 为单向、双向或环形链接，P 为首尾访问、插删和轮转。
// 已知位置插删、环轮转与拼接 O(1)，复制/遍历 O(n)，存储 O(n)。
#include <cstddef>
#include <stdexcept>
#include <utility>

namespace teaching::ds {

struct LinkStats { std::size_t insertions = 0, erasures = 0, rotations = 0; };

template<class T>
class SinglyLinkedList {
    struct Link { Link* next = nullptr; };
    struct Node : Link {
        explicit Node(T value) : value(std::move(value)) {}
        T value;
    };
public:
    class const_iterator {
    public:
        explicit const_iterator(const Link* link) : current_(link) {}
        const T& operator*() const { return static_cast<const Node*>(current_)->value; }
        const_iterator& operator++() { current_ = current_->next; return *this; }
        bool operator!=(const const_iterator& other) const { return current_ != other.current_; }
    private:
        const Link* current_;
    };
    SinglyLinkedList() = default;
    SinglyLinkedList(const SinglyLinkedList& other) {
        SinglyLinkedList pending;
        for (const auto& value : other) pending.push_back(value);
        swap(pending);
    }
    SinglyLinkedList(SinglyLinkedList&& other) noexcept { swap(other); }
    SinglyLinkedList& operator=(SinglyLinkedList other) noexcept { swap(other); return *this; }
    ~SinglyLinkedList() { clear(); }
    void swap(SinglyLinkedList& other) noexcept {
        std::swap(head_.next, other.head_.next);
        std::swap(tail_, other.tail_);
        std::swap(size_, other.size_);
        std::swap(stats_, other.stats_);
        if (!head_.next) tail_ = &head_;
        if (!other.head_.next) other.tail_ = &other.head_;
    }
    void push_front(T value) { insertAfter(&head_, std::move(value)); }
    void push_back(T value) { insertAfter(tail_, std::move(value)); }
    bool empty() const noexcept { return size_ == 0; }
    std::size_t size() const noexcept { return size_; }
    LinkStats stats() const noexcept { return stats_; }
    const_iterator begin() const noexcept { return const_iterator(head_.next); }
    const_iterator end() const noexcept { return const_iterator(nullptr); }
    void clear() noexcept {
        while (head_.next) {
            auto* node = static_cast<Node*>(head_.next);
            head_.next = node->next;
            delete node;
        }
        tail_ = &head_;
        stats_.erasures += size_;
        size_ = 0;
    }
private:
    Link head_;
    Link* tail_ = &head_;
    std::size_t size_ = 0;
    LinkStats stats_;
    void insertAfter(Link* previous, T value) {
        auto* node = new Node(std::move(value));
        node->next = previous->next;
        previous->next = node;
        if (tail_ == previous) tail_ = node;
        ++size_;
        ++stats_.insertions;
    }
};

template<class T>
class DoublyLinkedList {
    struct Link { Link* next; Link* previous; };
    struct Node : Link {
        explicit Node(T value) : Link{nullptr, nullptr}, value(std::move(value)) {}
        T value;
    };
public:
    class iterator {
        friend class DoublyLinkedList;
    public:
        T& operator*() const { return static_cast<Node*>(link_)->value; }
        T* operator->() const { return &**this; }
        iterator& operator++() { link_ = link_->next; return *this; }
        iterator& operator--() { link_ = link_->previous; return *this; }
        bool operator==(iterator other) const { return link_ == other.link_; }
        bool operator!=(iterator other) const { return !(*this == other); }
    private:
        explicit iterator(Link* link) : link_(link) {}
        Link* link_;
    };
    class const_iterator {
        friend class DoublyLinkedList;
    public:
        const T& operator*() const { return static_cast<const Node*>(link_)->value; }
        const T* operator->() const { return &**this; }
        const_iterator& operator++() { link_ = link_->next; return *this; }
        const_iterator& operator--() { link_ = link_->previous; return *this; }
        bool operator==(const_iterator other) const { return link_ == other.link_; }
        bool operator!=(const_iterator other) const { return !(*this == other); }
    private:
        explicit const_iterator(const Link* link) : link_(link) {}
        const Link* link_;
    };
    DoublyLinkedList() = default;
    DoublyLinkedList(const DoublyLinkedList& other) {
        DoublyLinkedList pending;
        for (const auto& value : other) pending.push_back(value);
        take(pending);
    }
    DoublyLinkedList(DoublyLinkedList&& other) noexcept { take(other); }
    DoublyLinkedList& operator=(DoublyLinkedList other) noexcept { clear(); take(other); return *this; }
    ~DoublyLinkedList() { clear(); }

    bool empty() const noexcept { return size_ == 0; }
    std::size_t size() const noexcept { return size_; }
    LinkStats stats() const noexcept { return stats_; }
    iterator begin() noexcept { return iterator(head_.next); }
    iterator end() noexcept { return iterator(&head_); }
    const_iterator begin() const noexcept { return const_iterator(head_.next); }
    const_iterator end() const noexcept { return const_iterator(&head_); }
    T& front() { requireValue(); return *begin(); }
    const T& front() const { requireValue(); return *begin(); }
    T& back() { requireValue(); return *--end(); }
    const T& back() const { requireValue(); return *--end(); }
    void push_front(T value) { insert(begin(), std::move(value)); }
    void push_back(T value) { insert(end(), std::move(value)); }
    void pop_front() { requireValue(); erase(begin()); }
    void pop_back() { requireValue(); erase(--end()); }
    iterator insert(iterator position, T value) {
        Link* right = position.link_;
        Link* left = right->previous;
        auto* node = new Node(std::move(value));
        // 先钩右侧，再钩左侧，头哨兵与普通结点使用同样的规则。
        node->next = right;
        right->previous = node;
        node->previous = left;
        left->next = node;
        ++size_;
        ++stats_.insertions;
        return iterator(node);
    }
    iterator erase(iterator position) {
        Link* link = position.link_;
        if (link == &head_) throw std::out_of_range("cannot erase the sentinel");
        auto* next = link->next;
        next->previous = link->previous;
        link->previous->next = next;
        delete static_cast<Node*>(link);
        --size_;
        ++stats_.erasures;
        return iterator(next);
    }
    void clear() noexcept {
        while (!empty()) erase(begin());
    }
private:
    Link head_{&head_, &head_};
    std::size_t size_ = 0;
    LinkStats stats_;
    void requireValue() const {
        if (empty()) throw std::out_of_range("list is empty");
    }
    void take(DoublyLinkedList& other) noexcept {
        size_ = other.size_;
        stats_ = other.stats_;
        if (!other.empty()) {
            head_ = other.head_;
            head_.next->previous = head_.previous->next = &head_;
            other.head_ = {&other.head_, &other.head_};
            other.size_ = 0;
            other.stats_ = {};
        }
    }
};

template<class T>
class CircularList {
    struct Node {
        T value;
        Node* next = nullptr;
    };
public:
    CircularList() = default;
    CircularList(const CircularList& other) {
        CircularList pending;
        auto* node = other.tail_ ? other.tail_->next : nullptr;
        for (std::size_t i = 0; i < other.size_; ++i, node = node->next) pending.push_back(node->value);
        swap(pending);
    }
    CircularList(CircularList&& other) noexcept { swap(other); }
    CircularList& operator=(CircularList other) noexcept { swap(other); return *this; }
    ~CircularList() { clear(); }

    void swap(CircularList& other) noexcept {
        std::swap(tail_, other.tail_);
        std::swap(size_, other.size_);
        std::swap(stats_, other.stats_);
    }
    bool empty() const noexcept { return tail_ == nullptr; }
    std::size_t size() const noexcept { return size_; }
    LinkStats stats() const noexcept { return stats_; }
    const T& front() const {
        if (empty()) throw std::out_of_range("circular list is empty");
        return tail_->next->value;
    }
    void push_back(T value) {
        auto* node = new Node{std::move(value)};
        node->next = tail_ ? tail_->next : node;
        if (tail_) tail_->next = node;
        tail_ = node;
        ++size_;
        ++stats_.insertions;
    }
    void rotate(std::size_t count = 1) noexcept {
        if (!tail_) return;
        count %= size_;
        while (count--) { tail_ = tail_->next; ++stats_.rotations; }
    }
    void pop_front() {
        if (empty()) throw std::out_of_range("circular list is empty");
        auto* first = tail_->next;
        if (first == tail_) tail_ = nullptr;
        else tail_->next = first->next;
        delete first;
        --size_;
        ++stats_.erasures;
    }
    // 拼接两个环只改两个尾结点的后继。
    void append(CircularList& other) noexcept {
        if (&other == this || other.empty()) return;
        if (!empty()) std::swap(tail_->next, other.tail_->next);
        tail_ = other.tail_;
        size_ += other.size_;
        stats_.insertions += other.stats_.insertions;
        other.tail_ = nullptr;
        other.size_ = 0;
        other.stats_ = {};
    }
    void clear() noexcept {
        if (!tail_) return;
        auto* current = tail_->next;
        tail_->next = nullptr;
        while (current) {
            auto* next = current->next;
            delete current;
            current = next;
        }
        tail_ = nullptr;
        stats_.erasures += size_;
        size_ = 0;
    }
private:
    Node* tail_ = nullptr;
    std::size_t size_ = 0;
    LinkStats stats_;
};

}  // namespace teaching::ds
