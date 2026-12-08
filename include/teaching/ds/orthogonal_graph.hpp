#pragma once

// ADT (D,R,P)：D 为顶点与带权有向弧，R 为入弧和出弧十字链，P 为插弧、遍历、拓扑、关键路径和最短路。
// 十字链 O(V+E) 空间；DFS、BFS、拓扑与 AOE O(V+E) 时间，顺序选点 Dijkstra O(V²+E)。
#include "stack_queue.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace teaching::ds {

struct GraphStats { std::size_t visited = 0, edges_examined = 0, relaxations = 0; };

template<class VertexData, class Weight>
class OrthogonalDigraph {
public:
    static constexpr std::size_t none = static_cast<std::size_t>(-1);
    struct Vertex {
        VertexData value;
        std::size_t first_in = none, first_out = none, indegree = 0, outdegree = 0;
    };
    struct Arc { std::size_t tail_vex, head_vex, hlink, tlink; Weight weight; };
    struct Walk { SeqList<std::size_t> order; GraphStats stats; };
    struct Topology {
        SeqList<std::size_t> order, layers, cycle_vertices;
        GraphStats stats;
        bool acyclic() const { return cycle_vertices.empty(); }
    };
    struct Activity { std::size_t arc; Weight e, l, slack; };
    struct Critical {
        SeqList<Weight> ve, vl;
        SeqList<Activity> activities;
        SeqList<std::size_t> critical_arcs, path;
        Weight duration{};
        GraphStats stats;
    };
    struct Shortest {
        std::optional<Weight> distance;
        SeqList<std::size_t> path;
        GraphStats stats;
    };

    std::size_t addVertex(VertexData value) {
        vertices_.push_back({std::move(value)});
        return vertices_.size() - 1;
    }
    std::size_t addArc(std::size_t tail, std::size_t head, Weight weight) {
        auto& from = vertices_.at(tail);
        auto& to = vertices_.at(head);
        const auto id = arcs_.size();
        arcs_.push_back({tail, head, to.first_in, from.first_out, weight});
        from.first_out = to.first_in = id;
        ++from.outdegree;
        ++to.indegree;
        return id;
    }
    const SeqList<Vertex>& vertices() const noexcept { return vertices_; }
    const SeqList<Arc>& arcs() const noexcept { return arcs_; }

    Walk dfs(std::size_t start, bool reverse = false, bool iterative = false) const {
        vertices_.at(start);
        Walk result;
        SeqList<unsigned char> seen(vertices_.size());
        if (!iterative) {
            dfsVisit(start, reverse, seen, result);
            return result;
        }
        Stack<std::size_t> frames;
        seen[start] = 1;
        result.order.push_back(start);
        frames.push(first(start, reverse));
        while (!frames.empty()) {
            const auto arc = frames.top();
            if (arc == none) { frames.pop(); continue; }
            frames.top() = next(arc, reverse);
            ++result.stats.edges_examined;
            const auto id = adjacent(arc, reverse);
            if (!seen[id]) {
                seen[id] = 1;
                result.order.push_back(id);
                frames.push(first(id, reverse));
            }
        }
        result.stats.visited = result.order.size();
        return result;
    }

    Walk bfs(std::size_t start, bool reverse = false) const {
        vertices_.at(start);
        Walk result;
        SeqList<unsigned char> seen(vertices_.size());
        CircularQueue<std::size_t> pending(vertices_.size());
        pending.push(start);
        seen[start] = 1;
        while (!pending.empty()) {
            const auto id = pending.front();
            pending.pop();
            result.order.push_back(id);
            for (auto arc = first(id, reverse); arc != none; arc = next(arc, reverse)) {
                ++result.stats.edges_examined;
                const auto neighbor = adjacent(arc, reverse);
                if (!seen[neighbor]) {
                    seen[neighbor] = 1;
                    pending.push(neighbor);
                }
            }
        }
        result.stats.visited = result.order.size();
        return result;
    }

    Topology topological() const {
        Topology result;
        const auto count = vertices_.size();
        result.layers.resize(count);
        SeqList<std::size_t> indegree;
        CircularQueue<std::size_t> ready(count);
        for (std::size_t id = 0; id < count; ++id) {
            indegree.push_back(vertices_[id].indegree);
            if (!indegree.back()) ready.push(id);
        }
        while (!ready.empty()) {
            const auto from = ready.front();
            ready.pop();
            result.order.push_back(from);
            for (auto index = vertices_[from].first_out; index != none; index = arcs_[index].tlink) {
                ++result.stats.edges_examined;
                const auto to = arcs_[index].head_vex;
                result.layers[to] = std::max(result.layers[to], result.layers[from] + 1);
                if (!--indegree[to]) ready.push(to);
            }
        }
        result.stats.visited = result.order.size();
        // 拓扑残余还可能含环的下游，按强连通分量只报告真正位于环内的课程。
        if (result.order.size() != count) result.cycle_vertices = cycleVertices(result.stats);
        return result;
    }

    Critical criticalPath() const {
        const auto topology = topological();
        if (!topology.acyclic()) throw std::invalid_argument("有向图包含环。");
        Critical result;
        result.stats = topology.stats;
        const auto count = vertices_.size();
        result.ve.resize(count);
        SeqList<std::size_t> previous(count, none);
        for (const auto from : topology.order) {
            for (auto index = vertices_[from].first_out; index != none; index = arcs_[index].tlink) {
                const auto& arc = arcs_[index];
                requireNonnegative(arc.weight);
                const auto date = add(result.ve[from], arc.weight);
                ++result.stats.edges_examined;
                if (date > result.ve[arc.head_vex] || previous[arc.head_vex] == none) {
                    result.ve[arc.head_vex] = date;
                    previous[arc.head_vex] = from;
                    ++result.stats.relaxations;
                }
            }
        }
        std::size_t finish = none;
        for (std::size_t id = 0; id < count; ++id) {
            if (finish == none || result.ve[id] > result.duration) {
                finish = id;
                result.duration = result.ve[id];
            }
        }
        result.vl = SeqList<Weight>(count, result.duration);
        for (std::size_t i = topology.order.size(); i > 0; --i) {
            const auto from = topology.order[i - 1];
            for (auto index = vertices_[from].first_out; index != none; index = arcs_[index].tlink) {
                const auto& arc = arcs_[index];
                result.vl[from] = std::min(result.vl[from], result.vl[arc.head_vex] - arc.weight);
                ++result.stats.edges_examined;
            }
        }
        for (std::size_t id = 0; id < arcs_.size(); ++id) {
            const auto& arc = arcs_[id];
            const auto e = result.ve[arc.tail_vex];
            const auto l = result.vl[arc.head_vex] - arc.weight;
            result.activities.push_back({id, e, l, l - e});
            if (l == e) result.critical_arcs.push_back(id);
        }
        if (finish != none) result.path = restorePath(previous, finish);
        return result;
    }

    Shortest dijkstra(std::size_t start, std::size_t target) const {
        return dijkstra(start, target, [](const Arc& arc) { return arc.weight; });
    }
    template<class Cost>
    Shortest dijkstra(std::size_t start, std::size_t target, Cost cost) const {
        vertices_.at(start);
        vertices_.at(target);
        SeqList<Weight> costs;
        for (const auto& arc : arcs_) {
            const Weight weight = cost(arc);
            requireNonnegative(weight);
            costs.push_back(weight);
        }
        Shortest result;
        const auto count = vertices_.size();
        SeqList<std::optional<Weight>> distance(count);
        SeqList<unsigned char> done(count);
        SeqList<std::size_t> previous(count, none);
        distance[start] = Weight{};
        for (std::size_t step = 0; step < count; ++step) {
            std::size_t from = none;
            for (std::size_t id = 0; id < count; ++id) {
                if (!done[id] && distance[id] && (from == none || *distance[id] < *distance[from])) from = id;
            }
            if (from == none) break;
            ++result.stats.visited;
            if (from == target) {
                result.distance = distance[target];
                result.path = restorePath(previous, target);
                break;
            }
            done[from] = 1;
            for (auto index = vertices_[from].first_out; index != none; index = arcs_[index].tlink) {
                ++result.stats.edges_examined;
                const auto to = arcs_[index].head_vex;
                if (done[to]) continue;
                const auto candidate = add(*distance[from], costs[index]);
                if (!distance[to] || candidate < *distance[to]) {
                    distance[to] = candidate;
                    previous[to] = from;
                    ++result.stats.relaxations;
                }
            }
        }
        return result;
    }

private:
    SeqList<Vertex> vertices_;
    SeqList<Arc> arcs_;
    std::size_t first(std::size_t vertex, bool reverse) const {
        return reverse ? vertices_[vertex].first_in : vertices_[vertex].first_out;
    }
    std::size_t next(std::size_t arc, bool reverse) const { return reverse ? arcs_[arc].hlink : arcs_[arc].tlink; }
    std::size_t adjacent(std::size_t arc, bool reverse) const { return reverse ? arcs_[arc].tail_vex : arcs_[arc].head_vex; }
    void dfsVisit(std::size_t id, bool reverse, SeqList<unsigned char>& seen, Walk& result) const {
        seen[id] = 1;
        result.order.push_back(id);
        ++result.stats.visited;
        for (auto arc = first(id, reverse); arc != none; arc = next(arc, reverse)) {
            ++result.stats.edges_examined;
            const auto neighbor = adjacent(arc, reverse);
            if (!seen[neighbor]) dfsVisit(neighbor, reverse, seen, result);
        }
    }
    SeqList<std::size_t> cycleVertices(GraphStats& stats) const {
        SeqList<unsigned char> seen(vertices_.size());
        SeqList<std::size_t> finish, cycles;
        const auto finishVisit = [&](const auto& self, std::size_t id) -> void {
            seen[id] = 1;
            for (auto index = first(id, false); index != none; index = next(index, false)) {
                ++stats.edges_examined;
                const auto dest = adjacent(index, false);
                if (!seen[dest]) self(self, dest);
            }
            finish.push_back(id);
        };
        for (std::size_t id = 0; id < vertices_.size(); ++id) if (!seen[id]) finishVisit(finishVisit, id);
        for (auto& value : seen) value = 0;
        for (std::size_t i = finish.size(); i > 0; --i) {
            const auto id = finish[i - 1];
            if (seen[id]) continue;
            Walk component;
            dfsVisit(id, true, seen, component);
            stats.edges_examined += component.stats.edges_examined;
            bool cycle = component.order.size() > 1;
            for (auto arc = first(id, false); !cycle && arc != none; arc = next(arc, false)) {
                ++stats.edges_examined;
                cycle = adjacent(arc, false) == id;
            }
            if (cycle) for (auto member : component.order) cycles.push_back(member);
        }
        return cycles;
    }
    static void requireNonnegative(Weight weight) {
        if (weight < Weight{} || (std::is_floating_point_v<Weight> && !std::isfinite(weight))) {
            throw std::invalid_argument("有向网边权必须为非负有限值。");
        }
    }
    static Weight add(Weight a, Weight b) {
        if (a > std::numeric_limits<Weight>::max() - b) throw std::overflow_error("有向网路径权值溢出。");
        return a + b;
    }
    static SeqList<std::size_t> restorePath(const SeqList<std::size_t>& previous, std::size_t target) {
        Stack<std::size_t> reverse;
        for (auto id = target; id != none; id = previous[id]) reverse.push(id);
        SeqList<std::size_t> result;
        while (!reverse.empty()) {
            result.push_back(reverse.top());
            reverse.pop();
        }
        return result;
    }
};

}  // namespace teaching::ds
