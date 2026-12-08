#pragma once

// ADT (D,R,P)：D 为课程大纲结点，R 为首孩子与下一兄弟链接，P 为添加根、孩子和遍历森林。
// 已知父结点追加摊销 O(1)，遍历 O(n)，链接存储 O(n)，递归或显式栈最坏 O(n)。
#include "stack_queue.hpp"

namespace teaching::ds {

struct TreeTraversalStats { std::size_t visits = 0, stack_pushes = 0; };

template<class T>
class ChildSiblingTree {
public:
    static constexpr std::size_t none = static_cast<std::size_t>(-1);
    struct Node {
        T value;
        std::size_t first_child = none, next_sibling = none, last_child = none;
    };
    struct Traversal { SeqList<std::size_t> order; TreeTraversalStats stats; };

    ChildSiblingTree() = default;
    ChildSiblingTree(const ChildSiblingTree&) = default;
    ChildSiblingTree(ChildSiblingTree&& other) noexcept
        : nodes_(std::move(other.nodes_)), first_root_(std::exchange(other.first_root_, none)),
          last_root_(std::exchange(other.last_root_, none)) {}
    ChildSiblingTree& operator=(ChildSiblingTree other) noexcept {
        nodes_.swap(other.nodes_);
        std::swap(first_root_, other.first_root_);
        std::swap(last_root_, other.last_root_);
        return *this;
    }
    ~ChildSiblingTree() = default;

    std::size_t append(T value, std::size_t parent = none) {
        if (parent != none && parent >= nodes_.size()) throw std::out_of_range("outline parent");
        const auto id = nodes_.size();
        nodes_.push_back({std::move(value)});
        auto& first = parent == none ? first_root_ : nodes_[parent].first_child;
        auto& last = parent == none ? last_root_ : nodes_[parent].last_child;
        if (last == none) first = id;
        else nodes_[last].next_sibling = id;
        last = id;
        return id;
    }
    const SeqList<Node>& nodes() const noexcept { return nodes_; }
    std::size_t root() const noexcept { return first_root_; }
    Traversal traverse(bool preorder, bool iterative) const {
        Traversal result;
        if (!iterative) {
            visit(first_root_, preorder, result);
            return result;
        }
        Stack<std::pair<std::size_t, bool>> stack;
        const auto push = [&](std::size_t id, bool emit) {
            if (id == none) return;
            stack.push({id, emit});
            ++result.stats.stack_pushes;
        };
        push(first_root_, false);
        while (!stack.empty()) {
            const auto [id, emit] = stack.top();
            stack.pop();
            if (emit) {
                record(result, id);
            } else {
                push(nodes_[id].next_sibling, false);
                if (!preorder) push(id, true);
                push(nodes_[id].first_child, false);
                if (preorder) push(id, true);
            }
        }
        return result;
    }
private:
    SeqList<Node> nodes_;
    std::size_t first_root_ = none, last_root_ = none;
    static void record(Traversal& result, std::size_t id) {
        result.order.push_back(id);
        ++result.stats.visits;
    }
    void visit(std::size_t id, bool pre, Traversal& result) const {
        if (id == none) return;
        if (pre) record(result, id);
        visit(nodes_[id].first_child, pre, result);
        if (!pre) record(result, id);
        visit(nodes_[id].next_sibling, pre, result);
    }
};

}  // namespace teaching::ds
