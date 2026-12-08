#pragma once

// ADT (D,R,P)：D 为带权档位和合并结点，R 为由低频优先合并所得二叉树，P 为建树、路径及 WPL。
// 用自建小根堆构造 O(n log n)，统计遍历 O(n)，存储 O(n)。
#include "seq_list.hpp"
#include "stack_queue.hpp"

#include <cstdint>
#include <limits>
#include <utility>

namespace teaching::ds {

struct HuffmanStats {
    std::uint64_t total_weight = 0, wpl = 0;
    std::size_t comparisons = 0;
    double averageDepth() const noexcept {
        return total_weight ? static_cast<double>(wpl) / static_cast<double>(total_weight) : 0;
    }
};

template<class T>
class HuffmanTree {
public:
    static constexpr std::size_t none = static_cast<std::size_t>(-1);
    struct Leaf { T label; std::uint64_t weight; };
    struct Node { std::uint64_t weight; std::size_t leaf = none, left = none, right = none; };

    explicit HuffmanTree(SeqList<Leaf> leaves = {}) : leaves_(std::move(leaves)), depths_(leaves_.size()) {
        SeqList<std::size_t> heap;
        for (std::size_t i = 0; i < leaves_.size(); ++i) {
            nodes_.push_back({leaves_[i].weight, i});
            insert(heap, i);
        }
        while (heap.size() > 1) {
            const auto left = remove(heap);
            const auto right = remove(heap);
            const auto weight = checkedAdd(nodes_[left].weight, nodes_[right].weight);
            nodes_.push_back({weight, none, left, right});
            insert(heap, nodes_.size() - 1);
        }
        if (!heap.empty()) {
            root_ = heap.front();
            stats_.total_weight = nodes_[root_].weight;
            measure();
        }
    }
    HuffmanTree(const HuffmanTree&) = default;
    HuffmanTree(HuffmanTree&& other) noexcept
        : leaves_(std::move(other.leaves_)), nodes_(std::move(other.nodes_)), depths_(std::move(other.depths_)),
          root_(std::exchange(other.root_, none)), stats_(std::exchange(other.stats_, {})) {}
    HuffmanTree& operator=(HuffmanTree other) noexcept {
        leaves_.swap(other.leaves_);
        nodes_.swap(other.nodes_);
        depths_.swap(other.depths_);
        std::swap(root_, other.root_);
        std::swap(stats_, other.stats_);
        return *this;
    }
    ~HuffmanTree() = default;
    const SeqList<Leaf>& leaves() const noexcept { return leaves_; }
    const SeqList<Node>& nodes() const noexcept { return nodes_; }
    const SeqList<std::size_t>& depths() const noexcept { return depths_; }
    std::size_t root() const noexcept { return root_; }
    HuffmanStats stats() const noexcept { return stats_; }

private:
    SeqList<Leaf> leaves_;
    SeqList<Node> nodes_;
    SeqList<std::size_t> depths_;
    std::size_t root_ = none;
    HuffmanStats stats_;

    static std::uint64_t checkedAdd(std::uint64_t a, std::uint64_t b) {
        if (a > std::numeric_limits<std::uint64_t>::max() - b) throw std::overflow_error("Huffman weight overflow");
        return a + b;
    }
    bool less(std::size_t a, std::size_t b) {
        ++stats_.comparisons;
        return nodes_[a].weight < nodes_[b].weight || (nodes_[a].weight == nodes_[b].weight && a < b);
    }
    void insert(SeqList<std::size_t>& heap, std::size_t node) {
        heap.push_back(node);
        for (auto i = heap.size() - 1; i > 0;) {
            const auto parent = (i - 1) / 2;
            if (!less(heap[i], heap[parent])) break;
            std::swap(heap[i], heap[parent]);
            i = parent;
        }
    }
    std::size_t remove(SeqList<std::size_t>& heap) {
        const auto root = heap.front();
        heap.front() = heap.back();
        heap.pop_back();
        for (std::size_t i = 0; 2 * i + 1 < heap.size();) {
            auto child = 2 * i + 1;
            if (child + 1 < heap.size() && less(heap[child + 1], heap[child])) ++child;
            if (!less(heap[child], heap[i])) break;
            std::swap(heap[i], heap[child]);
            i = child;
        }
        return root;
    }
    void measure() {
        Stack<std::pair<std::size_t, std::size_t>> pending;
        pending.push({root_, 0});
        while (!pending.empty()) {
            const auto [id, depth] = pending.top();
            pending.pop();
            const auto& node = nodes_[id];
            if (node.leaf != none) {
                depths_[node.leaf] = depth;
                if (depth && node.weight > std::numeric_limits<std::uint64_t>::max() / depth) {
                    throw std::overflow_error("Huffman WPL overflow");
                }
                stats_.wpl = checkedAdd(stats_.wpl, node.weight * depth);
            } else {
                pending.push({node.right, depth + 1});
                pending.push({node.left, depth + 1});
            }
        }
    }
};

}  // namespace teaching::ds
