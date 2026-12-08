#pragma once

// ADT (D,R,P)：D 为键值结点，R 为平衡二叉搜索树，P 为插入、删除、查找和区间遍历。
// 查找/插删 O(log n)，区间 O(log n+k)，遍历 O(n)，存储 O(n)，递归栈 O(log n)。
#include "seq_list.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace teaching::ds {

struct AvlStats {
    std::size_t comparisons = 0, left_rotations = 0, right_rotations = 0;
    int height = 0;
};

template<class K, class V>
class AvlMap {
    struct Node;
    using Pointer = std::unique_ptr<Node>;
    struct Node {
        template<class... Args>
        Node(Node* parent, const K& key, Args&&... args)
            : item(std::piecewise_construct, std::forward_as_tuple(key),
                   std::forward_as_tuple(std::forward<Args>(args)...)), parent(parent) {}
        std::pair<const K, V> item;
        Node* parent;
        Pointer left, right;
        int height = 1;
    };

public:
    template<class N>
    class Iterator {
        friend class AvlMap;
    public:
        decltype(auto) operator*() const { return (node_->item); }
        auto operator->() const { return &node_->item; }
        bool operator==(Iterator other) const { return node_ == other.node_; }
        bool operator!=(Iterator other) const { return !(*this == other); }
        Iterator& operator++() {
            if (node_->right) {
                node_ = leftmost(static_cast<N*>(node_->right.get()));
            } else {
                auto* parent = node_->parent;
                auto* child = node_;
                while (parent && parent->right.get() == child) {
                    child = parent;
                    parent = parent->parent;
                }
                node_ = parent;
            }
            return *this;
        }
    private:
        explicit Iterator(N* node) : node_(node) {}
        N* node_;
    };
    using iterator = Iterator<Node>;
    using const_iterator = Iterator<const Node>;

    AvlMap() = default;
    AvlMap(const AvlMap& other) : root_(clone(other.root_, nullptr)), size_(other.size_), counts_(other.counts_) {}
    AvlMap(AvlMap&& other) noexcept
        : root_(std::move(other.root_)), size_(std::exchange(other.size_, 0)),
          counts_(std::exchange(other.counts_, {})) {}
    AvlMap& operator=(AvlMap other) noexcept {
        root_.swap(other.root_);
        std::swap(size_, other.size_);
        std::swap(counts_, other.counts_);
        return *this;
    }
    ~AvlMap() = default;

    bool empty() const noexcept { return size_ == 0; }
    std::size_t size() const noexcept { return size_; }
    AvlStats stats() const noexcept {
        auto result = counts_;
        result.height = height(root_);
        return result;
    }
    iterator begin() { return iterator(leftmost(root_.get())); }
    iterator end() { return iterator(nullptr); }
    const_iterator begin() const { return const_iterator(leftmost(root_.get())); }
    const_iterator end() const { return const_iterator(nullptr); }
    iterator find(const K& key) { return iterator(locate(key)); }
    const_iterator find(const K& key) const { return const_iterator(locate(key)); }

    template<class... Args>
    std::pair<iterator, bool> try_emplace(const K& key, Args&&... args) {
        bool inserted = false;
        auto* node = insert(root_, nullptr, key, inserted, std::forward<Args>(args)...);
        return {iterator(node), inserted};
    }
    V& operator[](const K& key) { return try_emplace(key).first->second; }
    V& at(const K& key) {
        auto item = find(key);
        if (item == end()) throw std::out_of_range("AVL key");
        return item->second;
    }
    const V& at(const K& key) const {
        auto item = find(key);
        if (item == end()) throw std::out_of_range("AVL key");
        return item->second;
    }
    bool erase(const K& key) { return remove(root_, key); }

    SeqList<std::pair<K, V>> inOrder() const {
        SeqList<std::pair<K, V>> result;
        result.reserve(size_);
        for (const auto& [key, value] : *this) result.emplace_back(key, value);
        return result;
    }
    SeqList<std::pair<K, V>> rangeQuery(const K& low, const K& high) const {
        SeqList<std::pair<K, V>> result;
        if (!less(high, low)) range(root_.get(), low, high, result);
        return result;
    }

private:
    Pointer root_;
    std::size_t size_ = 0;
    mutable AvlStats counts_;

    bool less(const K& left, const K& right) const {
        ++counts_.comparisons;
        return std::less<K>{}(left, right);
    }
    static int height(const Pointer& node) noexcept { return node ? node->height : 0; }
    static int balance(const Pointer& node) noexcept { return height(node->left) - height(node->right); }
    static void update(Pointer& node) noexcept { node->height = 1 + std::max(height(node->left), height(node->right)); }
    template<class N> static N* leftmost(N* node) {
        while (node && node->left) node = node->left.get();
        return node;
    }
    static Pointer clone(const Pointer& node, Node* parent) {
        if (!node) return {};
        auto copy = std::make_unique<Node>(parent, node->item.first, node->item.second);
        copy->left = clone(node->left, copy.get());
        copy->right = clone(node->right, copy.get());
        copy->height = node->height;
        return copy;
    }
    Node* locate(const K& key) const {
        auto* node = root_.get();
        while (node) {
            if (less(key, node->item.first)) node = node->left.get();
            else if (less(node->item.first, key)) node = node->right.get();
            else break;
        }
        return node;
    }
    void rotateLeft(Pointer& root) noexcept {
        auto pivot = std::move(root->right);
        pivot->parent = root->parent;
        root->right = std::move(pivot->left);
        if (root->right) root->right->parent = root.get();
        root->parent = pivot.get();
        update(root);
        pivot->left = std::move(root);
        update(pivot);
        root = std::move(pivot);
        ++counts_.left_rotations;
    }
    void rotateRight(Pointer& root) noexcept {
        auto pivot = std::move(root->left);
        pivot->parent = root->parent;
        root->left = std::move(pivot->right);
        if (root->left) root->left->parent = root.get();
        root->parent = pivot.get();
        update(root);
        pivot->right = std::move(root);
        update(pivot);
        root = std::move(pivot);
        ++counts_.right_rotations;
    }
    void rebalance(Pointer& node) noexcept {
        if (!node) return;
        update(node);
        if (balance(node) > 1) {
            if (balance(node->left) < 0) rotateLeft(node->left);
            rotateRight(node);
        } else if (balance(node) < -1) {
            if (balance(node->right) > 0) rotateRight(node->right);
            rotateLeft(node);
        }
    }
    template<class... Args>
    Node* insert(Pointer& node, Node* parent, const K& key, bool& inserted, Args&&... args) {
        if (!node) {
            node = std::make_unique<Node>(parent, key, std::forward<Args>(args)...);
            ++size_;
            inserted = true;
            return node.get();
        }
        Node* result;
        if (less(key, node->item.first)) result = insert(node->left, node.get(), key, inserted, std::forward<Args>(args)...);
        else if (less(node->item.first, key)) result = insert(node->right, node.get(), key, inserted, std::forward<Args>(args)...);
        else return node.get();
        if (inserted) rebalance(node);
        return result;
    }
    Pointer detachMax(Pointer& node) noexcept {
        if (node->right) {
            auto predecessor = detachMax(node->right);
            rebalance(node);
            return predecessor;
        }
        auto maximum = std::move(node);
        node = std::move(maximum->left);
        if (node) node->parent = maximum->parent;
        return maximum;
    }
    bool remove(Pointer& node, const K& key) {
        if (!node) return false;
        bool removed;
        if (less(key, node->item.first)) removed = remove(node->left, key);
        else if (less(node->item.first, key)) removed = remove(node->right, key);
        else {
            auto old = std::move(node);
            if (old->left && old->right) {
                node = detachMax(old->left);
                node->left = std::move(old->left);
                node->right = std::move(old->right);
                if (node->left) node->left->parent = node.get();
                node->right->parent = node.get();
            } else {
                node = old->left ? std::move(old->left) : std::move(old->right);
            }
            if (node) node->parent = old->parent;
            --size_;
            removed = true;
        }
        if (removed) rebalance(node);
        return removed;
    }
    void range(const Node* node, const K& low, const K& high, SeqList<std::pair<K, V>>& out) const {
        if (!node) return;
        const auto& key = node->item.first;
        const bool below = less(key, low);
        const bool above = less(high, key);
        if (!below) range(node->left.get(), low, high, out);
        if (!below && !above) out.emplace_back(key, node->item.second);
        if (!above) range(node->right.get(), low, high, out);
    }
};

template<class K>
class AvlSet {
public:
    template<class... Args>
    auto emplace(Args&&... args) { return map_.try_emplace(K(std::forward<Args>(args)...)); }
    bool contains(const K& key) const { return map_.find(key) != map_.end(); }
    bool erase(const K& key) { return map_.erase(key); }
    std::size_t size() const { return map_.size(); }
    AvlStats stats() const { return map_.stats(); }
    SeqList<K> inOrder() const {
        SeqList<K> result;
        for (const auto& entry : map_) result.push_back(entry.first);
        return result;
    }
    SeqList<K> rangeQuery(const K& low, const K& high) const {
        SeqList<K> result;
        for (const auto& entry : map_.rangeQuery(low, high)) result.push_back(entry.first);
        return result;
    }
private:
    AvlMap<K, bool> map_;
};

}  // namespace teaching::ds
