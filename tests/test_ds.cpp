#include "teaching/ds/avl_tree.hpp"
#include "teaching/ds/child_sibling_tree.hpp"
#include "teaching/ds/expression_engine.hpp"
#include "teaching/ds/huffman_tree.hpp"
#include "teaching/ds/orthogonal_graph.hpp"
#include "teaching/ds/sparse_matrix.hpp"

#include <iostream>
#include <map>
#include <random>
#include <string>

using namespace teaching::ds;

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)

template<class Exception, class Run>
void rejects(Run run) {
    try { run(); } catch (const Exception&) { return; }
    throw std::runtime_error("expected exception");
}

struct Tracked {
    static int alive;
    static bool fail;
    int value;
    explicit Tracked(int val) : value(val) { ++alive; }
    Tracked(const Tracked& other) : value(other.value) {
        if (fail) throw std::runtime_error("forced copy failure");
        ++alive;
    }
    ~Tracked() { --alive; }
};
int Tracked::alive = 0;
bool Tracked::fail = false;

void testSequencesAndLists() {
    SeqList<std::string> values{"a", "c"};
    values.insert(values.begin() + 1, values[0]);
    CHECK(values.size() == 3 && values[1] == "a");
    CHECK(values.stats().relocations > 0);
    auto copy = values;
    copy.erase(copy.begin(), copy.begin() + 2);
    values.resize(5);
    values.resize(2);
    CHECK(copy.front() == "c" && values.size() == 2);
    copy = std::move(values);
    CHECK(values.empty() && copy.size() == 2);
    rejects<std::out_of_range>([&] { copy.at(2); });
    {
        SeqList<Tracked> tracked;
        tracked.emplace_back(3);
        Tracked::fail = true;
        rejects<std::runtime_error>([&] { tracked.reserve(4); });
        rejects<std::runtime_error>([&] { auto duplicate = tracked; });
        CHECK(tracked.size() == 1 && tracked[0].value == 3 && Tracked::alive == 1);
        Tracked::fail = false;
    }
    CHECK(Tracked::alive == 0);

    SinglyLinkedList<int> single;
    single.push_front(2); single.push_front(1); single.push_back(3);
    auto single_copy = single;
    auto single_move = std::move(single_copy);
    int value = 1;
    for (int item : single_move) CHECK(item == value++);
    CHECK(single_copy.empty());

    DoublyLinkedList<int> double_list;
    double_list.push_back(1); double_list.push_back(3);
    auto two = double_list.insert(--double_list.end(), 2);
    CHECK(*--two == 1 && *++two == 2);
    double_list.erase(two);
    auto double_copy = double_list;
    double_list = std::move(double_copy);
    CHECK(double_copy.empty() && double_list.front() == 1 && double_list.back() == 3);
    double_list.pop_back();
    double_list.pop_front();
    CHECK(double_list.empty());

    CircularList<int> circle, other;
    circle.push_back(1); circle.push_back(2);
    other.push_back(3); other.push_back(4);
    circle.append(other);
    CHECK(circle.size() == 4 && other.empty());
    circle.rotate(2);
    CHECK(circle.front() == 3 && circle.stats().rotations == 2);
    other = circle;
    circle.rotate();
    CHECK(circle.front() == 4 && other.front() == 3);
}

void testStackQueue() {
    Stack<int> stack;
    stack.push(1); stack.push(2);
    auto stack_copy = stack;
    CHECK(stack_copy.top() == 2);
    stack.pop();
    CHECK(stack.top() == 1 && stack_copy.top() == 2);
    LinkedStack<int> linked;
    linked.push(1); linked.push(2);
    auto copied = linked;
    linked.pop();
    CHECK(linked.top() == 1 && copied.top() == 2);

    SharedStack<int> history(3);
    history.pushLeft(1); history.pushRight(2); history.pushLeft(3);
    rejects<std::overflow_error>([&] { history.pushRight(4); });
    auto copy = history;
    history.popLeft();
    CHECK(history.leftTop() == 1 && history.rightTop() == 2 && copy.leftTop() == 3);
    history.clearRight();
    rejects<std::out_of_range>([&] { history.popRight(); });

    CircularQueue<int> queue(3);
    queue.push(1); queue.push(2); queue.push(3);
    CHECK(queue.full() && queue.size() == 3);
    queue.pop(); queue.pop();
    queue.push(4); queue.push(5);
    CHECK(queue.full() && queue.front() == 3 && queue.rearIndex() == 1);
    auto moved = std::move(queue);
    CHECK(queue.empty() && moved.size() == 3);
    Deque<int> deque;
    deque.push_back(2); deque.push_front(1); deque.push_back(3);
    deque.pop_back(); deque.pop_front();
    CHECK(deque.front() == 2 && deque.back() == 2);
}

void testAvl() {
    for (const auto& order : {SeqList<int>{3,2,1}, SeqList<int>{1,2,3}, SeqList<int>{3,1,2}, SeqList<int>{1,3,2}}) {
        AvlMap<int, int> tree;
        for (int key : order) tree[key] = key;
        auto metrics = tree.stats();
        CHECK(metrics.height == 2 && metrics.left_rotations + metrics.right_rotations >= 1);
        CHECK(tree.erase(2) && tree.size() == 2);
        CHECK(tree.inOrder()[1].first == 3);
    }
    std::mt19937 engine(19);
    AvlMap<int, int> tree;
    std::map<int, int> expected;
    for (int i = 0; i < 2500; ++i) {
        const int key = static_cast<int>(engine() % 160);
        if (engine() % 3 == 0) CHECK(tree.erase(key) == (expected.erase(key) != 0));
        else { tree[key] = i; expected[key] = i; }
        auto current = tree.begin();
        for (const auto& row : expected) {
            CHECK(current != tree.end() && current->first == row.first && current->second == row.second);
            ++current;
        }
        CHECK(current == tree.end() && tree.stats().height < 14);
    }
    auto copy = tree;
    auto moved = std::move(copy);
    CHECK(copy.empty() && moved.inOrder() == tree.inOrder());
    for (const auto& row : moved.rangeQuery(20, 40)) CHECK(row.first >= 20 && row.first <= 40);
    AvlSet<int> set;
    CHECK(set.emplace(4).second && !set.emplace(4).second && set.contains(4));
    CHECK(set.erase(4) && !set.contains(4));
}

void testCalculationStructures() {
    CHECK(ExpressionEngine::balanced("(())") && !ExpressionEngine::balanced(")("));
    const auto postfix = ExpressionEngine::toPostfix("-(3 - exam) / 2 + 1e1");
    const auto lookup = [](const std::string& id) -> std::optional<double> {
        return id == "exam" ? std::optional<double>(9) : std::nullopt;
    };
    const auto result = ExpressionEngine::evaluate(postfix, lookup);
    CHECK(result.value == 13 && result.steps == postfix.size() && postfix[3].text == "u-");
    for (const auto* invalid : {"", "2(3)", "1+", "a**b", "(", "1.2.3", "2e+"}) {
        rejects<std::invalid_argument>([&] { ExpressionEngine::toPostfix(invalid); });
    }
    rejects<std::invalid_argument>([&] { ExpressionEngine::evaluate(ExpressionEngine::toPostfix("9/0"), lookup); });
    rejects<std::invalid_argument>([&] { ExpressionEngine::evaluate(ExpressionEngine::toPostfix("missing"), lookup); });
    SparseMatrix<int> matrix(2, 4);
    matrix.append({0,2,0}); matrix.append({0,3,4}); matrix.append({1,2,5});
    const auto result_matrix = matrix.fastTranspose();
    CHECK(result_matrix.num[2] == 2 && result_matrix.cpot[3] == 2);
    CHECK(result_matrix.matrix.rows() == 4 && result_matrix.matrix.columns() == 2);
    CHECK(result_matrix.matrix.triples()[0].value == 0 && result_matrix.matrix.triples()[1].col == 1);
    CHECK(matrix.fastTranspose().matrix.fastTranspose().matrix.triples()[2].value == 5);
    HuffmanTree<int> huffman({{0,5},{1,9},{2,12},{3,13},{4,16},{5,45}});
    CHECK(huffman.nodes().size() == 11 && huffman.stats().wpl == 224);
    CHECK(HuffmanTree<int>({{0,0}}).stats().averageDepth() == 0);
    ChildSiblingTree<int> tree;
    auto root = tree.append(0);
    auto left = tree.append(1, root);
    tree.append(2, left);
    tree.append(3, root);
    tree.append(4);
    CHECK(tree.traverse(true, false).order == tree.traverse(true, true).order);
    CHECK(tree.traverse(false, false).order == tree.traverse(false, true).order);
    const SeqList<std::size_t> expected{2, 1, 3, 0, 4};
    CHECK(tree.traverse(false, false).order == expected);
}

void testGraph() {
    OrthogonalDigraph<int, int> graph;
    for (int i = 0; i < 5; ++i) graph.addVertex(i);
    graph.addArc(0,1,3); graph.addArc(0,2,2);
    graph.addArc(1,3,4); graph.addArc(2,3,2); graph.addArc(3,4,1);
    CHECK(graph.dfs(0).order == graph.dfs(0,false,true).order);
    CHECK(graph.bfs(4,true).order.size() == 5 && graph.vertices()[3].indegree == 2);
    CHECK(graph.topological().layers[4] == 3);
    const auto critical = graph.criticalPath();
    CHECK(critical.duration == 8 && critical.critical_arcs.size() == 3 && critical.path[1] == 1);
    const auto shortest = graph.dijkstra(0,4);
    CHECK(shortest.distance == 5 && shortest.path[1] == 2);
    CHECK(!graph.dijkstra(4,0).distance);
    auto copy = graph;
    copy.addArc(3,1,1);
    const auto cycle = copy.topological().cycle_vertices;
    CHECK(cycle.size() == 2);
    rejects<std::invalid_argument>([&] { copy.criticalPath(); });
    graph.addArc(0,4,-1);
    rejects<std::invalid_argument>([&] { graph.dijkstra(0,4); });
}

void testCore();

int main() {
    try {
        testSequencesAndLists();
        testStackQueue();
        testAvl();
        testCalculationStructures();
        testGraph();
        testCore();
        std::cout << "Phase 1–2: 手写数据结构与业务核心测试通过。\n";
    } catch (const std::exception& error) {
        std::cerr << "test failed: " << error.what() << '\n';
        return 1;
    }
}
