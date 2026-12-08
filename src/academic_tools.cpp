#include "teaching/grade_book.hpp"
#include "teaching/ds/child_sibling_tree.hpp"
#include "teaching/ds/expression_engine.hpp"
#include "academic_rules.hpp"
#include "algorithms.hpp"

#include <algorithm>
#include <cmath>

namespace teaching {
namespace {

using ds::ExpressionEngine;
constexpr auto outline_none = ds::ChildSiblingTree<CourseOutlineNode>::none;

const auto prerequisiteKey = [](const CoursePrerequisite& row) {
    return std::tie(row.prereq_course_id, row.course_id);
};

ExpressionEngine::Postfix compileFormula(std::string_view expression) {
    if (expression.size() > 1024) throw std::invalid_argument("公式最多 1024 字节。");
    if (!ExpressionEngine::balanced(expression)) throw std::invalid_argument("公式括号不平衡。");
    auto postfix = ExpressionEngine::toPostfix(expression);
    for (const auto& token : postfix) {
        if (!token.operation && !token.number && token.text != "regular" && token.text != "hw_avg" &&
            token.text != "exam" && token.text != "total_prev") {
            throw std::invalid_argument("未知公式变量：" + token.text);
        }
    }
    return postfix;
}

std::string cycleMessage(const ds::SeqList<std::string>& courses) {
    std::string message = "课程先修关系成环";
    for (const auto& course : courses) message += " " + course;
    return message;
}

CurriculumGraph makeGraph(const ds::SeqList<Course>& courses, const ds::SeqList<CoursePrerequisite>& prerequisites) {
    CurriculumGraph graph;
    ds::AvlMap<std::string, std::size_t> indices;
    for (const auto& course : courses) indices.try_emplace(course.id, graph.addVertex(course));
    for (const auto& edge : prerequisites) {
        const auto from = indices.find(edge.prereq_course_id);
        const auto to = indices.find(edge.course_id);
        if (from == indices.end() || to == indices.end()) throw std::invalid_argument("先修关系包含未知课程。");
        if (edge.duration_terms <= 0) throw std::invalid_argument("先修时长须为正整数学期。");
        graph.addArc(from->second, to->second, edge.duration_terms);
    }
    return graph;
}

std::size_t courseIndex(const CurriculumGraph& graph, const std::string& id) {
    const auto& vertices = graph.vertices();
    const auto row = detail::lowerBound(vertices, [&](const auto& vertex) { return vertex.value.id < id; });
    if (row == vertices.end() || row->value.id != id) throw std::invalid_argument("unknown course: " + id);
    return static_cast<std::size_t>(row - vertices.begin());
}

ds::SeqList<std::string> ids(const CurriculumGraph& graph, const ds::SeqList<std::size_t>& order,
                            std::size_t omitted = CurriculumGraph::none) {
    ds::SeqList<std::string> result;
    result.reserve(order.size());
    for (const auto index : order) if (index != omitted) result.push_back(graph.vertices()[index].value.id);
    return result;
}

void requireAcyclic(const CurriculumGraph& graph) {
    const auto plan = graph.topological();
    if (!plan.acyclic()) throw PrerequisiteCycle(ids(graph, plan.cycle_vertices));
}

}  // namespace

PrerequisiteCycle::PrerequisiteCycle(ds::SeqList<std::string> courses)
    : std::invalid_argument(cycleMessage(courses)), courses(std::move(courses)) {}

void GradeBook::validateAcademicData() {
    auto& edges = data_.prerequisites;
    detail::mergeSort(edges, [](const auto& a, const auto& b) { return prerequisiteKey(a) < prerequisiteKey(b); });
    for (std::size_t i = 1; i < edges.size(); ++i) {
        if (prerequisiteKey(edges[i - 1]) == prerequisiteKey(edges[i])) throw std::invalid_argument("重复的课程先修关系。");
    }
    if (!edges.empty()) requireAcyclic(curriculumGraph());

    auto formulas = std::move(data_.grade_formulas);
    for (std::size_t i = 0; i < formulas.size(); ++i) {
        if (gradeFormula(formulas[i].offering_id, formulas[i].updated_by)) throw std::invalid_argument("重复的总评公式。");
        setFormula(std::move(formulas[i]));
    }

    auto& outline = data_.course_outline;
    for (const auto& node : outline) {
        course(node.course_id);
        if (node.node_id.empty() || node.title.empty() || !std::isfinite(node.hours) || node.hours < 0) {
            throw std::invalid_argument("课程大纲结点须有编号、标题和非负学时。");
        }
    }
    ds::AvlSet<std::string> with_outline;
    for (const auto& node : outline) with_outline.emplace(node.course_id);
    for (const auto& course_id : with_outline.inOrder()) courseOutline(course_id);
}

CurriculumGraph GradeBook::curriculumGraph() const { return makeGraph(data_.courses, data_.prerequisites); }

CoursePrerequisite GradeBook::addPrerequisite(CoursePrerequisite edge) {
    auto& rows = data_.prerequisites;
    const auto position = detail::lowerBound(rows, [&](const auto& row) { return prerequisiteKey(row) < prerequisiteKey(edge); });
    if (position != rows.end() && prerequisiteKey(*position) == prerequisiteKey(edge)) {
        throw std::invalid_argument("重复的课程先修关系。");
    }
    course(edge.prereq_course_id);
    course(edge.course_id);
    if (edge.duration_terms <= 0) throw std::invalid_argument("先修时长须为正整数学期。");
    auto graph = curriculumGraph();
    graph.addArc(courseIndex(graph, edge.prereq_course_id), courseIndex(graph, edge.course_id), edge.duration_terms);
    requireAcyclic(graph);
    rows.insert(position, edge);
    return edge;
}

CurriculumDependencies GradeBook::courseDependencies(const std::string& course_id) const {
    const auto graph = curriculumGraph();
    const auto start = courseIndex(graph, course_id);
    const auto pre_dfs = graph.dfs(start, true);
    const auto pre_bfs = graph.bfs(start, true);
    const auto post_dfs = graph.dfs(start, false, true);
    const auto post_bfs = graph.bfs(start);
    return {ids(graph, pre_dfs.order, start), ids(graph, pre_bfs.order, start),
            ids(graph, post_dfs.order, start), ids(graph, post_bfs.order, start),
            {pre_dfs.stats.visited + pre_bfs.stats.visited + post_dfs.stats.visited + post_bfs.stats.visited,
             pre_dfs.stats.edges_examined + pre_bfs.stats.edges_examined + post_dfs.stats.edges_examined + post_bfs.stats.edges_examined, 0}};
}

CurriculumPlan GradeBook::curriculumTopologicalPlan() const {
    auto graph = curriculumGraph();
    auto topology = graph.topological();
    return {std::move(graph), std::move(topology)};
}

CurriculumSchedule GradeBook::curriculumCriticalPath() const {
    auto graph = curriculumGraph();
    auto schedule = graph.criticalPath();
    return {std::move(graph), std::move(schedule)};
}

LearningPath GradeBook::shortestLearningPath(const std::string& student_id, const std::string& target) const {
    student(student_id);
    ds::AvlSet<std::string> completed;
    const auto passing = Score(6000);
    for (const auto& grade : data_.grades) {
        if (grade.student_id == student_id && grade.total && !(*grade.total < passing)) {
            completed.emplace(offering(grade.offering_id).course_id);
        }
    }
    return shortestLearningPath(completed.inOrder(), target);
}

LearningPath GradeBook::shortestLearningPath(const ds::SeqList<std::string>& completed, const std::string& target) const {
    auto graph = curriculumGraph();
    const auto target_index = courseIndex(graph, target);
    const auto count = graph.vertices().size();
    ds::SeqList<unsigned char> passed(count), needed(count);
    ds::SeqList<std::int64_t> credits(count);
    for (const auto& id : completed) passed[courseIndex(graph, id)] = 1;
    const auto source = graph.addVertex({"", "", 0});
    LearningPath result;
    const auto dependencies = graph.bfs(target_index, true);
    for (const auto index : dependencies.order) needed[index] = 1;
    for (std::size_t index = 0; index < count; ++index) {
        if (!needed[index]) continue;
        const auto& vertex = graph.vertices()[index];
        if (!passed[index] && index != target_index) {
            if (!vertex.value.credits_hundredths) throw std::invalid_argument("前置课程缺少学分：" + vertex.value.id);
            credits[index] = *vertex.value.credits_hundredths;
            result.outstanding_prerequisites.push_back(vertex.value.id);
        }
        if (!vertex.indegree || passed[index]) graph.addArc(source, index, 0);
    }
    const auto route = graph.dijkstra(source, target_index, [&](const CurriculumGraph::Arc& arc) {
        return credits[arc.head_vex];
    });
    if (!route.distance) throw std::logic_error("先修有向无环图中缺少学习路径。");
    result.path = ids(graph, route.path, source);
    result.credits_hundredths = *route.distance;
    result.stats = route.stats;
    return result;
}

MergedGrades GradeBook::mergeOfferingGrades(const std::string& a, const std::string& b, bool by_total) const {
    if (a == b) throw std::invalid_argument("请选择两个不同的开课。");
    const auto getRows = [&](const std::string& offering_id) {
        auto source = by_total ? rank(offering_id) : roster(offering_id);
        ds::SeqList<MergedGradeRow> rows;
        rows.reserve(source.size());
        for (auto& row : source) rows.push_back({offering_id, std::move(row)});
        return rows;
    };
    detail::MergeStats stats;
    auto rows = detail::mergeSortedLists(getRows(a), getRows(b), [&](const auto& left, const auto& right) {
        if (by_total) {
            const auto x = left.row.grade ? left.row.grade->total : std::nullopt;
            const auto y = right.row.grade ? right.row.grade->total : std::nullopt;
            if (!(x == y)) return y < x;
        }
        return left.row.student.id < right.row.student.id;
    }, stats);
    return {std::move(rows), stats.comparisons};
}

GradeRange GradeBook::gradeRange(const std::string& offering_id, Score low, Score high) const {
    if (high < low) throw std::invalid_argument("最低分不得高于最高分。");
    ds::AvlMap<std::pair<int, std::string>, GradeRow> index;
    for (const auto& row : roster(offering_id)) {
        if (row.grade && row.grade->total) index.try_emplace(std::make_pair(row.grade->total->hundredths_, row.student.id), row);
    }
    GradeRange result;
    result.build = index.stats();
    for (auto& entry : index.rangeQuery({low.hundredths_, ""}, {high.hundredths_ + 1, ""})) {
        result.rows.push_back(std::move(entry.second));
    }
    result.query = {index.stats().comparisons - result.build.comparisons, 0, 0, result.build.height};
    return result;
}

GradeMatrix GradeBook::gradeSparseMatrix(bool transposed) const {
    GradeMatrix result;
    ds::AvlMap<std::string, std::size_t> students, courses;
    for (const auto& student : data_.students) {
        students.try_emplace(student.id, result.rows.size());
        result.rows.push_back(student.id);
    }
    for (const auto& course : data_.courses) {
        courses.try_emplace(course.id, result.columns.size());
        result.columns.push_back(course.id);
    }
    ds::AvlMap<std::pair<std::size_t, std::size_t>, int> totals;
    for (const auto& grade : data_.grades) {
        if (!grade.total) continue;
        const auto position = std::make_pair(students.at(grade.student_id), courses.at(offering(grade.offering_id).course_id));
        auto& current = totals[position];
        current = std::max(current, grade.total->hundredths_);
    }
    result.matrix = ds::SparseMatrix<int>(students.size(), courses.size());
    for (const auto& [key, score] : totals) result.matrix.append({key.first, key.second, score});
    if (transposed) {
        auto transpose = result.matrix.fastTranspose();
        result.matrix = std::move(transpose.matrix);
        result.rows.swap(result.columns);
        result.num = std::move(transpose.num);
        result.cpot = std::move(transpose.cpot);
        result.steps = transpose.steps;
        result.transposed = true;
    }
    return result;
}

GradeDecisionTree GradeBook::huffmanGradeDecisionTree(const std::optional<std::string>& offering_id) const {
    if (offering_id) offering(*offering_id);
    using Tree = ds::HuffmanTree<std::string>;
    ds::SeqList<Tree::Leaf> leaves;
    for (const auto& band : detail::gradeTiers) leaves.push_back({Score(band.points).format(), 0});
    for (const auto& grade : data_.grades) {
        if ((!offering_id || *offering_id == grade.offering_id) && grade.total) ++leaves[detail::gradeTier(grade.total->hundredths_)].weight;
    }
    std::uint64_t total = 0, linear = 0;
    for (std::size_t i = 0; i < leaves.size(); ++i) {
        total += leaves[i].weight;
        linear += leaves[i].weight * std::min(i + 1, leaves.size() - 1);
    }
    return {Tree(std::move(leaves)), total ? static_cast<double>(linear) / static_cast<double>(total) : 0};
}

ds::SeqList<StudentRecord> GradeBook::studentTimeline(const std::string& student_id, const std::optional<std::string>& staff_id) const {
    auto records = studentRecords(student_id, staff_id);
    ds::SinglyLinkedList<StudentRecord> timeline;
    for (std::size_t i = records.size(); i > 0; --i) timeline.push_front(std::move(records[i - 1]));
    ds::SeqList<StudentRecord> result;
    result.reserve(timeline.size());
    for (const auto& record : timeline) result.push_back(record);
    return result;
}

ds::SeqList<HomeworkReviewLink> GradeBook::homeworkReviewChain(const std::string& id) const {
    ds::DoublyLinkedList<HomeworkRosterRow> queue;
    for (auto& row : homeworkRoster(id)) if (row.submission) queue.push_back(std::move(row));
    ds::SeqList<HomeworkReviewLink> result;
    result.reserve(queue.size());
    for (auto current = queue.begin(); current != queue.end(); ++current) {
        auto previous = current;
        auto next = current;
        --previous;
        ++next;
        result.push_back({*current, previous == queue.end() ? "" : previous->student.id,
                         next == queue.end() ? "" : next->student.id});
    }
    return result;
}

ds::SeqList<Person> GradeBook::rollCall(const std::string& id, std::size_t offset, std::size_t count, std::size_t step) const {
    ds::CircularList<Person> circle;
    for (auto& row : roster(id)) circle.push_back(std::move(row.student));
    if (count > circle.size()) throw std::invalid_argument("点名人数不可超过本班人数。");
    if (!step) throw std::invalid_argument("轮转步长必须大于零。");
    ds::SeqList<Person> result;
    circle.rotate(offset);
    for (std::size_t i = 0; i < count; ++i) {
        result.push_back(circle.front());
        circle.pop_front();
        circle.rotate(step - 1);
    }
    return result;
}

CourseOutline GradeBook::courseOutline(const std::string& course_id) const {
    course(course_id);
    ds::AvlMap<std::string, const CourseOutlineNode*> nodes;
    ds::AvlMap<std::string, ds::SeqList<const CourseOutlineNode*>> children;
    for (const auto& node : data_.course_outline) {
        if (node.course_id != course_id) continue;
        if (!nodes.try_emplace(node.node_id, &node).second) throw std::invalid_argument("重复的大纲结点：" + node.node_id);
        children[node.parent_id].push_back(&node);
    }
    for (const auto& [id, node] : nodes) {
        if (!node->parent_id.empty() && nodes.find(node->parent_id) == nodes.end()) throw std::invalid_argument("大纲父结点不存在：" + id);
    }
    ds::ChildSiblingTree<CourseOutlineNode> tree;
    const auto append = [&](const auto& self, const std::string& id, std::size_t parent) -> void {
        const auto found = children.find(id);
        if (found == children.end()) return;
        for (const auto* node : found->second) {
            const auto index = tree.append(*node, parent);
            self(self, node->node_id, index);
        }
    };
    append(append, "", outline_none);
    if (tree.nodes().size() != nodes.size()) throw std::invalid_argument("课程大纲包含父子环。");
    CourseOutline result;
    const auto label = [&](std::size_t index) -> std::string {
        return index == outline_none ? "" : tree.nodes()[index].value.node_id;
    };
    for (const auto& node : tree.nodes()) result.nodes.push_back({node.value, label(node.first_child), label(node.next_sibling)});
    const auto traverse = [&](bool preorder, bool iterative) {
        auto traversal = tree.traverse(preorder, iterative);
        ds::SeqList<std::string> values;
        for (const auto index : traversal.order) values.push_back(label(index));
        result.visits += traversal.stats.visits;
        result.stack_pushes += traversal.stats.stack_pushes;
        return values;
    };
    result.preorder = traverse(true, false);
    result.postorder = traverse(false, false);
    result.iterative_preorder = traverse(true, true);
    result.iterative_postorder = traverse(false, true);
    return result;
}

std::optional<GradeFormula> GradeBook::gradeFormula(const std::string& id, const std::string& teacher_id) const {
    offering(id);
    requireAssignment(id, teacher_id);
    const auto& formulas = data_.grade_formulas;
    const auto found = detail::lowerBound(formulas, [&](const auto& row) { return row.offering_id < id; });
    return found == formulas.end() || found->offering_id != id ? std::nullopt : std::optional<GradeFormula>(*found);
}

GradeFormula GradeBook::setFormula(GradeFormula formula) {
    validateFormulaRecord(formula);
    compileFormula(formula.expression);
    auto& rows = data_.grade_formulas;
    const auto position = detail::lowerBound(rows, [&](const auto& row) { return row.offering_id < formula.offering_id; });
    if (position != rows.end() && position->offering_id == formula.offering_id) *position = formula;
    else rows.insert(position, formula);
    return formula;
}

FormulaPreview GradeBook::previewFormula(const std::string& id, const std::string& teacher_id, const ExamScores& exams,
                                         const std::optional<std::string>& expression) const {
    const auto saved = gradeFormula(id, teacher_id);
    if (!saved && !expression) throw std::invalid_argument("本开课尚未设置总评公式。");
    for (const auto& exam : exams) requireEnrollment(id, exam.first);
    const auto formula = compileFormula(expression ? *expression : saved->expression);
    FormulaPreview preview;
    for (const auto& token : formula) preview.postfix.push_back(token.text);
    for (auto& row : roster(id)) {
        const auto lookup = [&](const std::string& name) -> std::optional<double> {
            std::optional<Score> input;
            if (name == "hw_avg") input = homeworkAverage(id, row.student.id);
            else if (name == "exam") {
                const auto found = exams.find(row.student.id);
                if (found != exams.end()) input = found->second;
            } else if (row.grade) input = name == "regular" ? row.grade->regular : row.grade->total;
            return input ? std::optional<double>(input->hundredths_ / 100.0) : std::nullopt;
        };
        ds::AvlMap<std::string, double> inputs;
        std::string missing;
        for (const auto& token : formula) {
            if (token.operation || token.number || inputs.find(token.text) != inputs.end()) continue;
            const auto input = lookup(token.text);
            if (!input) { missing = token.text; break; }
            inputs.try_emplace(token.text, *input);
        }
        if (!missing.empty()) {
            preview.rows.push_back({std::move(row.student), std::nullopt, std::move(missing)});
            continue;
        }
        const auto evaluation = ExpressionEngine::evaluate(formula, [&](const std::string& key) -> std::optional<double> {
            return inputs.at(key);
        });
        if (evaluation.value < -1e-9 || evaluation.value > 100.0 + 1e-9) {
            throw std::invalid_argument("公式总评分超出 0–100：" + row.student.id);
        }
        preview.steps += evaluation.steps;
        const auto hundredths = std::clamp(evaluation.value, 0.0, 100.0) * 100;
        // 抵消二进制表示在半分位附近的误差，再按十进制四舍五入。
        preview.rows.push_back({std::move(row.student), Score(static_cast<int>(
            std::llround(hundredths + 1e-10))), ""});
    }
    return preview;
}

FormulaApplication GradeBook::applyFormula(const std::string& id, const std::string& teacher_id, const ExamScores& exams) {
    FormulaApplication result{previewFormula(id, teacher_id, exams), {}};
    for (const auto& row : result.preview.rows) {
        if (!row.result) continue;
        const auto before = gradeForStudent(id, row.student.id);
        Grade after = before.value_or(Grade{id, row.student.id, std::nullopt, std::nullopt, teacher_id});
        after.total = row.result;
        after.recorded_by = teacher_id;
        if (!(before == std::optional<Grade>(after))) result.edits.push_back({row.student.id, before, std::move(after)});
    }
    restoreGrades(id, teacher_id, result.edits, true);
    return result;
}

void GradeBook::restoreGrades(const std::string& id, const std::string& teacher_id, const GradeBatch& edits, bool redo) {
    requireAssignment(id, teacher_id);
    if (edits.empty()) return;
    auto pending = data_.grades;
    for (const auto& edit : edits) {
        const auto& expected = redo ? edit.before : edit.after;
        const auto& desired = redo ? edit.after : edit.before;
        const auto current = gradeForStudent(id, edit.student_id);
        if (!(current == expected)) throw std::invalid_argument("成绩已被其他操作更新，请重新加载：" + edit.student_id);
        const auto* regular = desired ? &desired->regular : nullptr;
        const auto calculated = homeworkAverage(id, edit.student_id);
        if (calculated && (!regular || !(*regular == calculated))) {
            throw std::invalid_argument("regular grade is calculated from reviewed homework");
        }
        if (desired && (desired->student_id != edit.student_id || desired->offering_id != id)) {
            throw std::invalid_argument("成绩快照与开课或学号不匹配。");
        }
        const auto key = std::tie(id, edit.student_id);
        const auto position = detail::lowerBound(pending, [&](const Grade& row) {
            return std::tie(row.offering_id, row.student_id) < key;
        });
        const bool present = position != pending.end() && std::tie(position->offering_id, position->student_id) == key;
        if (present && desired) *position = *desired;
        else if (present) pending.erase(position);
        else if (desired) pending.insert(position, *desired);
    }
    data_.grades.swap(pending);
}

namespace {

template<class Deliver>
ds::SeqList<NotificationBatch> runDeliveryQueue(std::size_t count, Deliver deliver) {
    ds::CircularQueue<std::size_t> queue(16);
    ds::SeqList<NotificationBatch> logs;
    for (std::size_t index = 0; index < count;) {
        while (!queue.full() && index < count) queue.push(index++);
        logs.push_back({logs.size() + 1, queue.frontIndex(), queue.rearIndex(), queue.size()});
        while (!queue.empty()) {
            deliver(queue.front());
            queue.pop();
        }
    }
    return logs;
}

}  // namespace

Notification GradeBook::queuedNotification(NotificationMessage message, ds::SeqList<NotificationDelivery> deliveries) {
    Notification notice{std::move(message), {}};
    notice.deliveries.reserve(deliveries.size());
    // 每条持久化递送记录在对应任务出队时生成。
    notice.batches = runDeliveryQueue(deliveries.size(), [&](std::size_t index) {
        notice.deliveries.push_back(std::move(deliveries[index]));
    });
    return notice;
}

ds::SeqList<NotificationBatch> notificationBatches(const Notification& notice) {
    return runDeliveryQueue(notice.deliveries.size(), [](std::size_t) {});
}

}  // namespace teaching
