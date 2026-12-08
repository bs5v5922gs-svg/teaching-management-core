#include "beijing_time.hpp"
#include "teaching/csv_store.hpp"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <mutex>
#include <random>
#include <sstream>

namespace {

using namespace teaching;
using Json = nlohmann::json;
using Request = httplib::Request;
using Response = httplib::Response;

class ApiError : public std::runtime_error {
public:
    ApiError(int status, const std::string& message, std::string field = {})
        : std::runtime_error(message), status(status), field(std::move(field)) {}

    int status;
    std::string field;
};

void writeJson(Response& response, Json payload, int status = 200) {
    response.status = status;
    response.set_content(payload.dump(), "application/json; charset=utf-8");
}

void writeError(Response& response, const ApiError& error) {
    Json body{{"message", error.what()}};
    if (!error.field.empty()) {
        body["field_errors"] = {{error.field, error.what()}};
    }
    writeJson(response, std::move(body), error.status);
}

ApiError businessError(const std::invalid_argument& error) {
    const std::string_view message = error.what();
    if (message.substr(0, 16) == "unknown student:") return {404, "学号不存在。", "student_id"};
    if (message.substr(0, 16) == "unknown teacher:") return {404, "工号不存在。", "teacher_id"};
    if (message.substr(0, 17) == "unknown offering:") return {404, "开课编号不存在。", "offering_id"};
    if (message.substr(0, 7) == "unknown") return {404, error.what()};
    if (message.find("regular grade is calculated") != std::string_view::npos) {
        return {422, "平时分已由批改作业接管。", "regular"};
    }
    if (message.find("成绩已被其他操作更新") == 0 || message.find("已保存公式发生变化") == 0) {
        return {409, error.what()};
    }
    if (message.find("not assigned") != std::string_view::npos ||
        message.find("not enrolled") != std::string_view::npos ||
        message.find("not authorized") != std::string_view::npos ||
        message.substr(0, 5) == "only ") {
        return {403, "当前人员无权执行该操作。"};
    }
    if (message.substr(0, 9) == "duplicate") return {409, error.what()};
    return {422, error.what()};
}

std::string pathId(const Request& request) {
    return request.matches[1].str();
}

std::optional<std::string> query(const Request& request, const char* name) {
    if (!request.has_param(name)) return std::nullopt;
    auto value = request.get_param_value(name);
    return value.empty() ? std::nullopt : std::optional<std::string>(std::move(value));
}

std::string requiredQuery(const Request& request, const char* name) {
    const auto value = query(request, name);
    if (!value) throw ApiError(422, std::string("缺少查询参数 ") + name + "。", name);
    return *value;
}

std::string text(const Json& body, const char* field, bool required = true) {
    const auto item = body.find(field);
    if (item == body.end() || item->is_null()) {
        if (!required) return {};
        throw ApiError(422, "请填写此项。", field);
    }
    if (!item->is_string()) throw ApiError(422, "请输入文本。", field);
    auto value = item->get<std::string>();
    if (value.find('\0') != std::string::npos) throw ApiError(422, "文本含无效字符。", field);
    if (required && value.find_first_not_of(" \t\r\n") == std::string::npos) {
        throw ApiError(422, "请填写此项。", field);
    }
    return value;
}

template <class Parse>
auto parseField(const char* field, const std::string& input, Parse parse) {
    try {
        return parse(input);
    } catch (const std::invalid_argument& error) {
        throw ApiError(422, error.what(), field);
    }
}

Score inputScore(const Json& input, const char* field) {
    if (!input.is_number() && !input.is_string()) {
        throw ApiError(422, "请输入 0–100 的数字，最多两位小数。", field);
    }
    try {
        return Score::parse(input.is_string() ? input.get<std::string>() : input.dump());
    } catch (const std::invalid_argument&) {
        throw ApiError(422, "请输入 0–100 的数字，最多两位小数。", field);
    }
}

ScoreChange scoreChange(const Json& body, const char* field) {
    const auto item = body.find(field);
    if (item == body.end()) return {};
    if (item->is_null()) return {true, std::nullopt};
    return {true, inputScore(*item, field)};
}

enum class Role { teacher, student, admin };

struct Actor {
    Role role;
    std::string id;
};

// 角色模拟器显式传送人员编号。服务仅监听本机，并核验业务关系和登记工号。
Actor identify(const Request& request, const GradeBook& book) {
    const auto actor = request.get_header_value("X-Teaching-Actor");
    const auto separator = actor.find(':');
    if (separator == std::string::npos || separator + 1 == actor.size()) {
        throw ApiError(401, "请选择角色模拟器中的身份。");
    }
    const auto kind = actor.substr(0, separator);
    const auto id = actor.substr(separator + 1);
    try {
        if (kind == "teacher") { book.teacher(id); return {Role::teacher, id}; }
        if (kind == "student") { book.student(id); return {Role::student, id}; }
        if (kind == "admin") { book.profileStaff(id); return {Role::admin, id}; }
    } catch (const std::invalid_argument&) {
        throw ApiError(403, "该模拟身份不存在或未获授权。");
    }
    throw ApiError(403, "未知的模拟角色。");
}

void requireRole(const Actor& actor, Role role) {
    if (actor.role != role) throw ApiError(403, "当前角色无权执行该操作。");
}

void requireActor(const Actor& actor, Role role, const std::string& id) {
    requireRole(actor, role);
    if (id != actor.id) throw ApiError(403, "请求中的人员编号与当前角色不一致。");
}

ds::SeqList<Offering> visibleOfferings(const GradeBook& book, const Actor& actor) {
    switch (actor.role) {
        case Role::admin: return book.offerings();
        case Role::teacher: return book.offeringsForTeacher(actor.id);
        case Role::student: return book.offeringsForStudent(actor.id);
    }
    throw std::logic_error("unhandled role");
}

void requireOffering(const GradeBook& book, const Actor& actor, const std::string& id) {
    book.offering(id);
    if (actor.role == Role::admin) return;
    const auto offerings = visibleOfferings(book, actor);
    if (std::none_of(offerings.begin(), offerings.end(), [&](const auto& row) { return row.id == id; })) {
        throw ApiError(403, "该开课不在当前人员的教学或选课范围内。", "offering_id");
    }
}

void requireStaffQuery(const Request& request, const Actor& actor) {
    requireActor(actor, Role::admin, requiredQuery(request, "staff_id"));
}

template <class Rows, class Encode>
Json rowsJson(const Rows& rows, Encode encode) {
    Json result = Json::array();
    for (const auto& row : rows) result.push_back(encode(row));
    return result;
}

template<class T>
Json listJson(const ds::SeqList<T>& rows) {
    return rowsJson(rows, [](const T& row) { return Json(row); });
}

template<class T>
Json indexJson(T index, T none) { return index == none ? Json(nullptr) : Json(index); }

Json withMeta(Json data, const char* structure, const char* algorithm,
              const char* time, const char* space, Json metrics = Json::object()) {
    data["ds_meta"] = {{"structure", structure}, {"algorithm", algorithm},
                       {"time_complexity", time}, {"space_complexity", space}, {"metrics", std::move(metrics)}};
    return data;
}

std::size_t sizeQuery(const Request& request, const char* name, std::size_t fallback) {
    const auto value = query(request, name);
    if (!value) return fallback;
    std::size_t result = 0;
    const auto* end = value->data() + value->size();
    const auto parse = std::from_chars(value->data(), end, result);
    if (parse.ec != std::errc{} || parse.ptr != end) throw ApiError(422, "请输入非负整数。", name);
    return result;
}

Json graphMetrics(const ds::GraphStats& stats) {
    return {{"visited", stats.visited}, {"edges_examined", stats.edges_examined}, {"relaxations", stats.relaxations}};
}

Json historyJson(GradeHistoryDepth depth) {
    const Json counts{{"undo_depth", depth.undo_depth}, {"redo_depth", depth.redo_depth}, {"remaining", depth.remaining}};
    return withMeta(counts, "对顶共享栈", "撤销与重做", "O(1) 栈操作，另计 CSV 写入", "O(共享容量)", counts);
}

ExamScores examScores(const Json& body) {
    ExamScores scores;
    const auto values = body.find("exam_scores");
    if (values == body.end()) return scores;
    if (!values->is_object()) throw ApiError(422, "期末分须按学号填写。", "exam_scores");
    for (auto item = values->begin(); item != values->end(); ++item) {
        scores.try_emplace(item.key(), inputScore(item.value(), "exam_scores"));
    }
    return scores;
}

template <class Value>
Json nullable(const std::optional<Value>& item) {
    return item ? Json(*item) : Json(nullptr);
}

Json hundredths(const std::optional<int>& value) {
    return value ? Json(*value / 100.0) : Json(nullptr);
}

Json scoreJson(const std::optional<Score>& value) {
    return value ? Json(std::stod(value->format())) : Json(nullptr);
}

Json personJson(const Person& row, const char* key) {
    return {{key, row.id}, {"name", row.name}};
}

Json teacherJson(const Person& row) { return personJson(row, "teacher_id"); }

Json studentJson(const Person& row) { return personJson(row, "student_id"); }

Json courseJson(const Course& row) {
    return {{"course_id", row.id}, {"name", row.name}, {"credits", hundredths(row.credits_hundredths)}};
}

Json offeringJson(const GradeBook& book, const Offering& row) {
    const auto& course = book.course(row.course_id);
    return {{"offering_id", row.id}, {"course_id", row.course_id}, {"term", row.term}, {"section", row.section},
            {"course_name", course.name}, {"credits", hundredths(course.credits_hundredths)}};
}

Json gradeJson(const Grade& row) {
    return {{"offering_id", row.offering_id}, {"student_id", row.student_id}, {"regular", scoreJson(row.regular)},
            {"total", scoreJson(row.total)}, {"recorded_by", row.recorded_by}};
}

Json gradeRowJson(const GradeBook& book, const std::string& offering_id, const GradeRow& row) {
    auto result = row.grade ? gradeJson(*row.grade) : Json{{"offering_id", offering_id}, {"regular", nullptr}, {"total", nullptr}};
    result.update(studentJson(row.student));
    result["regular_from_homework"] = book.homeworkManagesRegular(offering_id, row.student.id);
    return result;
}

Json lessonJson(const Lesson& row) {
    return {{"lesson_id", row.id}, {"offering_id", row.offering_id}, {"teacher_id", row.teacher_id},
            {"date", row.date}, {"topic", row.topic}};
}

Json attendanceJson(const Attendance& row) {
    return {{"lesson_id", row.lesson_id}, {"student_id", row.student_id},
            {"status", attendanceStatusName(row.status)}, {"recorded_by", row.recorded_by}};
}

Json homeworkJson(const Homework& row) {
    return {{"homework_id", row.id}, {"offering_id", row.offering_id}, {"teacher_id", row.teacher_id},
            {"title", row.title}, {"description", row.description}, {"due_at", row.due_at}};
}

Json submissionJson(const Homework& homework, const HomeworkSubmission& row) {
    return {{"homework_id", row.homework_id}, {"student_id", row.student_id},
            {"kind", row.kind == "file" ? "file-ref" : row.kind}, {"content", row.content},
            {"submitted_at", row.submitted_at}, {"is_late", isLate(homework, row)}, {"score", scoreJson(row.score)},
            {"feedback", row.feedback}, {"reviewed_by", row.reviewed_by}};
}

Json recordJson(const StudentRecord& row) {
    return {{"record_id", row.id}, {"student_id", row.student_id}, {"kind", studentRecordKindName(row.kind)},
            {"date", row.date}, {"title", row.title}, {"description", row.description}, {"offering_id", row.offering_id},
            {"severity", row.severity ? Json(recordSeverityName(*row.severity)) : Json(nullptr)}, {"staff_id", row.recorded_by}};
}

Json questionJson(const Question& row) {
    Json result{{"question_id", row.id}, {"offering_id", row.offering_id}, {"student_id", row.student_id},
                {"title", row.title}, {"body", row.body}, {"submitted_at", row.submitted_at},
                {"status", row.answer ? "answered" : "pending"}};
    if (row.answer) {
        result["answer"] = {{"teacher_id", row.answer->teacher_id}, {"body", row.answer->body},
                            {"updated_at", row.answer->updated_at}};
    }
    if (row.urgent) result["urgent"] = true;
    return result;
}

Json tutoringJson(const TutoringOverview& row) {
    return {{"tutoring_id", row.id}, {"offering_id", row.offering_id}, {"teacher_id", row.teacher_id},
            {"date", row.details.date}, {"topic", row.details.topic}, {"summary", row.details.summary}};
}

Json evaluationJson(const TeacherEvaluation& row) {
    return {{"offering_id", row.offering_id}, {"teacher_id", row.teacher_id}, {"student_id", row.student_id},
            {"score", row.score}, {"comment", row.comment}, {"updated_at", row.updated_at}};
}

Json noticeJson(const NotificationMessage& row) {
    return {{"notification_id", row.id}, {"staff_id", row.publisher_id}, {"unit", row.publishing_unit},
            {"title", row.title}, {"body", row.body}, {"published_at", row.published_at},
            {"offering_id", row.target.offering_id}, {"audience", notificationAudienceName(row.target.audience)}};
}

Json batchesJson(const ds::SeqList<NotificationBatch>& batches) {
    auto encoded = rowsJson(batches, [](const NotificationBatch& batch) {
        return Json{{"batch_index", batch.batch_index}, {"front", batch.front}, {"rear", batch.rear},
                    {"dequeued_count", batch.dequeued_count}};
    });
    std::size_t total = 0;
    for (const auto& batch : batches) total += batch.dequeued_count;
    return withMeta({{"batches", std::move(encoded)}}, "循环队列", "分批出队", "O(r)", "O(16) 队列",
                    {{"capacity", 16}, {"batch_count", batches.size()}, {"dequeued_count", total}});
}

NotificationTarget noticeTarget(const Json& body) {
    return {text(body, "offering_id", false), parseField("audience", text(body, "audience"), parseNotificationAudience)};
}

NotificationRecipient noticeRecipient(const Actor& actor, const std::string& role, const std::string& id) {
    const auto kind = parseField("role", role, parseRecipientRole);
    requireActor(actor, kind == RecipientRole::teacher ? Role::teacher : Role::student, id);
    return {kind, id};
}

std::optional<bool> readFilter(const std::optional<std::string>& filter) {
    if (!filter) return std::nullopt;
    if (*filter == "read") return true;
    if (*filter == "unread") return false;
    throw ApiError(422, "请选择已读或未读。", "status");
}

std::optional<QuestionStatus> questionFilter(const std::optional<std::string>& filter) {
    if (!filter) return std::nullopt;
    if (*filter == "pending") return QuestionStatus::pending;
    if (*filter == "answered") return QuestionStatus::answered;
    throw ApiError(422, "请选择待答复或已答复。", "status");
}

// 提问和通知的前端表单省略编号。由服务端分配，存储层仍检查重复。
std::string newId(const char* prefix) {
    std::random_device random;
    std::ostringstream stream;
    stream << prefix << std::hex << std::setfill('0');
    for (int i = 0; i < 4; ++i) stream << std::setw(8) << static_cast<std::uint32_t>(random());
    return stream.str();
}

class TeachingApi {
public:
    TeachingApi(httplib::Server& server, const CsvStore& store) : server_(server), store_(store) {}

    void registerRoutes() {
        registerAcademicRoutes();
        registerCoursesAndGrades();
        registerLessonsAndHomework();
        registerProfilesAndSupport();
        registerEvaluationsAndNotices();
    }

private:
    httplib::Server& server_;
    const CsvStore& store_;
    std::mutex history_mutex_;
    ds::AvlMap<std::pair<std::string, std::string>, GradeHistory> histories_;

    template <class Handler>
    void dispatch(const Request& request, Response& response, Handler handle) const {
        try {
            // 每个请求读取一致的快照，写操作复用 CsvStore 的锁及原子保存。
            const auto book = [&] {
                try { return store_.load(); }
                catch (const std::invalid_argument& error) { throw std::runtime_error(error.what()); }
            }();
            writeJson(response, handle(identify(request, book), book));
        } catch (const ApiError& error) {
            writeError(response, error);
        } catch (const PrerequisiteCycle& error) {
            writeJson(response, withMeta({{"message", error.what()}, {"cycle_courses", listJson(error.courses)}},
                "十字链表", "AOV 环检测与强连通分量", "O(V+E) 判环", "O(V+E)",
                {{"cycle_size", error.courses.size()}}), 400);
        } catch (const std::invalid_argument& error) {
            writeError(response, businessError(error));
        } catch (const std::exception& error) {
            std::cerr << "HTTP request failed: " << error.what() << '\n';
            writeError(response, {500, "服务端无法读取或保存数据，请检查数据目录。"});
        }
    }

    template <class Handler>
    void get(const std::string& path, Handler handle) {
        server_.Get("/api" + path, [this, handle](const Request& request, Response& response) {
            dispatch(request, response, [&](const Actor& actor, const GradeBook& book) {
                return handle(request, actor, book);
            });
        });
    }

    template <class Handler>
    void post(const std::string& path, Handler handle) {
        server_.Post("/api" + path, [this, handle](const Request& request, Response& response) {
            const auto type = request.get_header_value("Content-Type");
            if (type.substr(0, type.find(';')) != "application/json") {
                writeError(response, {415, "请求体须为 application/json。"});
                return;
            }
            const auto body = Json::parse(request.body, nullptr, false);
            if (!body.is_object()) {
                writeError(response, {400, "请求体须为有效的 JSON 对象。"});
                return;
            }
            dispatch(request, response, [&](const Actor& actor, const GradeBook& book) {
                return handle(request, actor, book, body);
            });
        });
    }

    void registerAcademicRoutes() {
        registerAdvancedGrades();
        registerCurriculum();
        registerCourseTools();
    }

    void registerAdvancedGrades() {
        get("/offerings/merge", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::teacher);
            const auto first = requiredQuery(request, "offering_a"), second = requiredQuery(request, "offering_b");
            requireOffering(book, actor, first);
            requireOffering(book, actor, second);
            const auto mode = query(request, "order").value_or("student");
            if (mode != "student" && mode != "total") throw ApiError(422, "请选择 student 或 total 排序。", "order");
            const auto merged = book.mergeOfferingGrades(first, second, mode == "total");
            auto rows = rowsJson(merged.rows, [&](const MergedGradeRow& row) {
                return gradeRowJson(book, row.offering_id, row.row);
            });
            return withMeta({{"rows", std::move(rows)}}, "顺序表", "有序表线性归并", "O(m+n) 归并，另计排序",
                            "O(m+n)", {{"comparisons", merged.comparisons}, {"rows", merged.rows.size()}});
        });
        get("/offerings/([^/]+)/grade-range", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::teacher);
            const auto id = pathId(request);
            requireOffering(book, actor, id);
            const auto low = inputScore(Json(requiredQuery(request, "low")), "low");
            const auto high = inputScore(Json(requiredQuery(request, "high")), "high");
            const auto result = book.gradeRange(id, low, high);
            auto rows = rowsJson(result.rows, [&](const GradeRow& row) { return gradeRowJson(book, id, row); });
            return withMeta({{"rows", std::move(rows)}}, "AVL", "区间中序查询", "O(log n+k) 查询，O(n log n) 建树", "O(n+k)",
                {{"height", result.build.height}, {"comparisons", result.query.comparisons},
                 {"build_comparisons", result.build.comparisons}, {"left_rotations", result.build.left_rotations},
                 {"right_rotations", result.build.right_rotations}});
        });
        get("/offerings/([^/]+)/formula", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::teacher);
            const auto formula = book.gradeFormula(pathId(request), actor.id);
            return withMeta({{"expression", formula ? Json(formula->expression) : Json(nullptr)},
                             {"updated_by", formula ? Json(formula->updated_by) : Json(nullptr)},
                             {"updated_at", formula ? Json(formula->updated_at) : Json(nullptr)}},
                            "顺序表", "读取总评公式", "O(log f)", "O(1)");
        });
        post("/offerings/([^/]+)/formula", [this](const Request& request, const Actor& actor, const GradeBook&, const Json& body) {
            requireRole(actor, Role::teacher);
            const auto saved = store_.setFormula({pathId(request), text(body, "expression"), actor.id, beijingTimeNow()});
            return withMeta({{"expression", saved.expression}, {"updated_by", saved.updated_by}, {"updated_at", saved.updated_at}},
                            "顺序栈", "式法校验与中缀转后缀", "O(L) 表达式检查", "O(L)");
        });
        post("/offerings/([^/]+)/formula/preview", [](const Request& request, const Actor& actor, const GradeBook& book, const Json& body) {
            requireRole(actor, Role::teacher);
            const auto expression = text(body, "expression", false);
            return formulaPreviewJson(book.previewFormula(pathId(request), actor.id, examScores(body),
                expression.empty() ? std::nullopt : std::optional<std::string>(expression)));
        });
        post("/offerings/([^/]+)/formula/apply", [this](const Request& request, const Actor& actor, const GradeBook&, const Json& body) {
            requireRole(actor, Role::teacher);
            const auto id = pathId(request);
            const auto exams = examScores(body);
            const std::lock_guard<std::mutex> lock(history_mutex_);
            const auto expectation = body.contains("expected_expression")
                ? std::optional<std::string>(text(body, "expected_expression")) : std::nullopt;
            auto result = store_.applyFormula(id, actor.id, exams, expectation);
            auto response = formulaPreviewJson(result.preview);
            response["updated_count"] = result.edits.size();
            auto& history = histories_[{actor.id, id}];
            history.remember(std::move(result.edits));
            response["history"] = historyJson(history.depth());
            return response;
        });
        get("/grades/history", [this](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::teacher);
            const auto id = requiredQuery(request, "offering_id");
            requireOffering(book, actor, id);
            const std::lock_guard<std::mutex> lock(history_mutex_);
            const auto history = histories_.find({actor.id, id});
            return historyJson(history == histories_.end() ? GradeHistoryDepth{0, 0, 64} : history->second.depth());
        });
        post("/grades/(undo|redo)", [this](const Request& request, const Actor& actor, const GradeBook& book, const Json& body) {
            requireRole(actor, Role::teacher);
            const auto id = text(body, "offering_id");
            requireOffering(book, actor, id);
            const bool redo = request.matches[1] == "redo";
            const std::lock_guard<std::mutex> lock(history_mutex_);
            auto& history = histories_[{actor.id, id}];
            try {
                history.restore(redo, [&](const GradeBatch& batch) { store_.restoreGrades(id, actor.id, batch, redo); });
            } catch (const std::out_of_range& error) {
                throw ApiError(409, error.what());
            }
            return historyJson(history.depth());
        });
    }

    static Json formulaPreviewJson(const FormulaPreview& preview) {
        return withMeta({{"postfix", listJson(preview.postfix)}, {"rows", rowsJson(preview.rows, [](const FormulaRow& row) {
            auto result = studentJson(row.student);
            result["total"] = scoreJson(row.result);
            result["missing"] = row.missing;
            return result;
        })}}, "顺序栈", "后缀表达式求值", "O(nL) 求值，另计变量读取", "O(L) 每次求值",
                         {{"tokens", preview.postfix.size()}, {"steps", preview.steps}});
    }

    void registerCurriculum() {
        get("/curriculum/graph", [](const Request&, const Actor&, const GradeBook& book) {
            const auto plan = book.curriculumTopologicalPlan();
            const auto& graph = plan.graph;
            Json nodes = Json::array(), order = Json::array();
            for (std::size_t index = 0; index < graph.vertices().size(); ++index) {
                const auto& vertex = graph.vertices()[index];
                auto node = courseJson(vertex.value);
                node["layer"] = plan.topology.layers[index] + 1;
                node["indegree"] = vertex.indegree;
                node["outdegree"] = vertex.outdegree;
                nodes.push_back(std::move(node));
            }
            for (const auto index : plan.topology.order) order.push_back(graph.vertices()[index].value.id);
            auto edges = rowsJson(graph.arcs(), [&](const CurriculumGraph::Arc& arc) {
                return Json{{"prereq_course_id", graph.vertices()[arc.tail_vex].value.id},
                            {"course_id", graph.vertices()[arc.head_vex].value.id}, {"duration_terms", arc.weight}};
            });
            return withMeta({{"nodes", std::move(nodes)}, {"edges", std::move(edges)}, {"order", std::move(order)}},
                            "十字链表", "AOV 拓扑排序", "O(V+E) 拓扑", "O(V+E)", graphMetrics(plan.topology.stats));
        });
        post("/curriculum/prerequisites", [this](const Request&, const Actor& actor, const GradeBook&, const Json& body) {
            requireRole(actor, Role::admin);
            const auto duration = body.find("duration_terms");
            std::int64_t terms = 1;
            if (duration != body.end()) {
                if (!duration->is_number_integer() ||
                    (duration->is_number_unsigned() && duration->get<std::uint64_t>() > static_cast<std::uint64_t>(INT64_MAX))) {
                    throw ApiError(422, "先修时长须为正整数学期。", "duration_terms");
                }
                terms = duration->get<std::int64_t>();
                if (terms <= 0) throw ApiError(422, "先修时长须为正整数学期。", "duration_terms");
            }
            const auto saved = store_.addPrerequisite({text(body, "prereq_course_id"), text(body, "course_id"), terms});
            return withMeta({{"prereq_course_id", saved.prereq_course_id}, {"course_id", saved.course_id}, {"duration_terms", terms}},
                            "十字链表", "AOV 环检测", "O(V+E) 判环", "O(V+E)", {{"inserted", 1}});
        });
        get("/curriculum/dependencies", [](const Request& request, const Actor&, const GradeBook& book) {
            const auto result = book.courseDependencies(requiredQuery(request, "course_id"));
            return withMeta({{"prerequisites_dfs", listJson(result.prerequisites_dfs)}, {"prerequisites_bfs", listJson(result.prerequisites_bfs)},
                             {"unlocks_dfs", listJson(result.unlocks_dfs)}, {"unlocks_bfs", listJson(result.unlocks_bfs)}},
                            "十字链表", "双向 DFS 与 BFS", "O(V+E)", "O(V)", graphMetrics(result.stats));
        });
        get("/curriculum/critical-path", [](const Request&, const Actor&, const GradeBook& book) {
            const auto plan = book.curriculumCriticalPath();
            const auto& graph = plan.graph;
            const auto& schedule = plan.schedule;
            Json vertices = Json::array(), path = Json::array();
            for (std::size_t index = 0; index < graph.vertices().size(); ++index) {
                vertices.push_back({{"course_id", graph.vertices()[index].value.id}, {"ve", schedule.ve[index]},
                                    {"vl", schedule.vl[index]}, {"slack", schedule.vl[index] - schedule.ve[index]}});
            }
            for (auto index : schedule.path) path.push_back(graph.vertices()[index].value.id);
            auto edges = rowsJson(schedule.activities, [&](const CurriculumGraph::Activity& row) {
                const auto& arc = graph.arcs()[row.arc];
                return Json{{"from", graph.vertices()[arc.tail_vex].value.id}, {"to", graph.vertices()[arc.head_vex].value.id},
                            {"e", row.e}, {"l", row.l}, {"slack", row.slack}, {"critical", row.slack == 0}};
            });
            return withMeta({{"vertices", std::move(vertices)}, {"activities", std::move(edges)}, {"path", std::move(path)},
                             {"minimum_terms", schedule.duration}},
                            "十字链表", "AOE 关键路径", "O(V+E)", "O(V+E)", graphMetrics(schedule.stats));
        });
        get("/curriculum/learning-path", [](const Request& request, const Actor& actor, const GradeBook& book) {
            const auto target = requiredQuery(request, "target_course_id");
            LearningPath result;
            if (const auto student = query(request, "student_id")) {
                if (actor.role != Role::admin) requireActor(actor, Role::student, *student);
                result = book.shortestLearningPath(*student, target);
            } else {
                ds::SeqList<std::string> completed;
                const auto slots = request.get_param_value_count("completed");
                for (std::size_t i = 0; i < slots; ++i) completed.push_back(request.get_param_value("completed", i));
                result = book.shortestLearningPath(completed, target);
            }
            return withMeta({{"path", listJson(result.path)}, {"credits", static_cast<double>(result.credits_hundredths) / 100},
                             {"outstanding_prerequisites", listJson(result.outstanding_prerequisites)}},
                            "十字链表", "Dijkstra 单源最短路径", "O(V²+E)", "O(V+E)", graphMetrics(result.stats));
        });
    }

    void registerCourseTools() {
        get("/courses/([^/]+)/outline", [](const Request& request, const Actor&, const GradeBook& book) {
            const auto outline = book.courseOutline(pathId(request));
            auto rows = rowsJson(outline.nodes, [](const OutlineEntry& row) {
                const auto& node = row.node;
                return Json{{"node_id", node.node_id}, {"parent_id", node.parent_id}, {"title", node.title},
                            {"hours", node.hours}, {"first_child", row.first_child}, {"next_sibling", row.next_sibling}};
            });
            return withMeta({{"nodes", std::move(rows)}, {"preorder", listJson(outline.preorder)}, {"postorder", listJson(outline.postorder)},
                             {"iterative_preorder", listJson(outline.iterative_preorder)}, {"iterative_postorder", listJson(outline.iterative_postorder)}},
                            "孩子兄弟树", "先根与后根遍历", "O(n) 遍历", "O(n)", {{"visits", outline.visits}, {"stack_pushes", outline.stack_pushes}});
        });
        get("/analytics/grade-matrix", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::admin);
            const auto flag = query(request, "transpose").value_or("0");
            if (flag != "0" && flag != "1") throw ApiError(422, "transpose 应为 0 或 1。", "transpose");
            const auto result = book.gradeSparseMatrix(flag == "1");
            auto triples = rowsJson(result.matrix.triples(), [](const ds::Triple<int>& item) {
                return Json{{"row", item.row}, {"col", item.col}, {"value", item.value / 100.0}};
            });
            return withMeta({{"rows", listJson(result.rows)}, {"columns", listJson(result.columns)}, {"triples", std::move(triples)},
                             {"density", result.matrix.density()}, {"transposed", result.transposed},
                             {"num", listJson(result.num)}, {"cpot", listJson(result.cpot)}},
                            "三元组顺序表", flag == "1" ? "快速转置" : "压缩成绩矩阵", "O(nu+tu) 转置",
                            "O(nu+tu) 含结果", {{"steps", result.steps}, {"tu", result.matrix.triples().size()}});
        });
        get("/analytics/huffman-tiers", [](const Request& request, const Actor& actor, const GradeBook& book) {
            const auto id = query(request, "offering_id");
            if (actor.role != Role::admin) {
                requireRole(actor, Role::teacher);
                requireOffering(book, actor, requiredQuery(request, "offering_id"));
            }
            const auto result = book.huffmanGradeDecisionTree(id);
            const auto& tree = result.tree;
            const auto stats = tree.stats();
            const auto no_index = ds::HuffmanTree<std::string>::none;
            Json tiers = Json::array();
            for (std::size_t i = 0; i < tree.leaves().size(); ++i) {
                tiers.push_back({{"label", tree.leaves()[i].label}, {"frequency", tree.leaves()[i].weight}, {"depth", tree.depths()[i]}});
            }
            auto nodes = rowsJson(tree.nodes(), [&](const auto& node) {
                return Json{{"weight", node.weight}, {"left", indexJson(node.left, no_index)},
                            {"right", indexJson(node.right, no_index)}, {"leaf", indexJson(node.leaf, no_index)}};
            });
            return withMeta({{"tiers", std::move(tiers)}, {"nodes", std::move(nodes)}, {"root", indexJson(tree.root(), no_index)},
                             {"wpl", stats.wpl}, {"average_depth", stats.averageDepth()}, {"sequential_average", result.sequential_average}},
                            "哈夫曼树", "小根堆合并频度", "O(t log t) 建树", "O(t)", {{"comparisons", stats.comparisons}, {"weight", stats.total_weight}});
        });
        get("/homeworks/([^/]+)/review-chain", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::teacher);
            const auto& homework = book.homework(pathId(request));
            requireOffering(book, actor, homework.offering_id);
            const auto chain = book.homeworkReviewChain(homework.id);
            auto rows = rowsJson(chain, [&](const HomeworkReviewLink& link) {
                auto result = submissionJson(homework, *link.row.submission);
                result.update(studentJson(link.row.student));
                result["previous_student_id"] = link.previous_student_id;
                result["next_student_id"] = link.next_student_id;
                return result;
            });
            return withMeta({{"rows", std::move(rows)}}, "双向链表", "批改前驱与后继", "O(1) 邻接，O(n) 建链", "O(n)", {{"submissions", chain.size()}});
        });
        get("/offerings/([^/]+)/roll-call", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::teacher);
            const auto id = pathId(request);
            requireOffering(book, actor, id);
            const auto offset = sizeQuery(request, "offset", 0), step = sizeQuery(request, "step", 1);
            const auto count = sizeQuery(request, "count", 1);
            const auto people = book.rollCall(id, offset, count, step);
            return withMeta({{"students", rowsJson(people, studentJson)}}, "循环链表", "步进轮值点名",
                            "O(n+轮转次数)", "O(n)", {{"offset", offset}, {"step", step}, {"selected", people.size()}});
        });
        get("/notifications/([^/]+)/batches", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireStaffQuery(request, actor);
            const auto& notice = book.notificationForStaff(actor.id, pathId(request));
            if (notice.message.publisher_id != actor.id) throw ApiError(403, "仅发布人可查看递送详情。");
            return batchesJson(notificationBatches(notice));
        });
    }

    void registerCoursesAndGrades() {
        get("/offerings", [](const Request& request, const Actor& actor, const GradeBook& book) {
            if (auto id = query(request, "teacher_id")) requireActor(actor, Role::teacher, *id);
            if (auto id = query(request, "student_id")) requireActor(actor, Role::student, *id);
            if (auto id = query(request, "staff_id")) requireActor(actor, Role::admin, *id);
            return rowsJson(visibleOfferings(book, actor), [&](const Offering& row) { return offeringJson(book, row); });
        });
        get("/courses/([^/]+)", [](const Request& request, const Actor&, const GradeBook& book) {
            return courseJson(book.course(pathId(request)));
        });
        get("/offerings/([^/]+)", [](const Request& request, const Actor& actor, const GradeBook& book) {
            const auto id = pathId(request);
            requireOffering(book, actor, id);
            auto result = offeringJson(book, book.offering(id));
            result["teachers"] = rowsJson(book.teachersForOffering(id), teacherJson);
            return result;
        });
        get("/teachers/([^/]+)", [](const Request& request, const Actor&, const GradeBook& book) {
            return teacherJson(book.teacher(pathId(request)));
        });
        get("/students/([^/]+)", [](const Request& request, const Actor&, const GradeBook& book) {
            return studentJson(book.student(pathId(request)));
        });
        get("/search", [](const Request& request, const Actor&, const GradeBook& book) {
            const auto result = book.search(requiredQuery(request, "keyword"));
            return Json{{"teachers", rowsJson(result.teachers, teacherJson)}, {"students", rowsJson(result.students, studentJson)},
                        {"courses", rowsJson(result.courses, courseJson)}};
        });
        get("/offerings/([^/]+)/(roster|rank|score-query)", [](const Request& request, const Actor& actor, const GradeBook& book) {
            const auto id = pathId(request);
            const auto action = request.matches[2].str();
            requireOffering(book, actor, id);
            if (actor.role == Role::student || (action != "roster" && actor.role != Role::teacher)) {
                throw ApiError(403, "当前角色无法查看教学班成绩。");
            }
            if (actor.role == Role::admin) {
                return rowsJson(book.roster(id), [](const GradeRow& row) { return studentJson(row.student); });
            }
            ds::SeqList<GradeRow> rows;
            if (action == "rank") rows = book.rank(id);
            else if (action == "score-query") rows = book.findTotal(id, inputScore(Json(requiredQuery(request, "total")), "total"));
            else rows = book.roster(id);
            return rowsJson(rows, [&](const GradeRow& row) { return gradeRowJson(book, id, row); });
        });
        get("/students/([^/]+)/grades", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireActor(actor, Role::student, pathId(request));
            auto rows = book.offeringsForStudent(actor.id);
            if (const auto filter = query(request, "offering_id")) {
                requireOffering(book, actor, *filter);
                rows = {book.offering(*filter)};
            }
            return rowsJson(rows, [&](const Offering& row) {
                const auto grade = book.gradeForStudent(row.id, actor.id);
                auto result = offeringJson(book, row);
                result["regular"] = grade ? scoreJson(grade->regular) : Json(nullptr);
                result["total"] = grade ? scoreJson(grade->total) : Json(nullptr);
                return result;
            });
        });
        post("/offerings/([^/]+)/grades", [this](const Request& request, const Actor& actor, const GradeBook& book, const Json& body) {
            requireActor(actor, Role::teacher, text(body, "teacher_id"));
            const auto offering_id = pathId(request);
            requireOffering(book, actor, offering_id);
            const auto student_id = text(body, "student_id");
            book.student(student_id);
            const GradeChanges changes{scoreChange(body, "regular"), scoreChange(body, "total")};
            const std::lock_guard<std::mutex> lock(history_mutex_);
            auto edit = store_.recordWithRevision(offering_id, student_id, actor.id, changes);
            const auto response = gradeJson(*edit.after);
            if (!(edit.before == edit.after)) {
                GradeBatch batch;
                batch.push_back(std::move(edit));
                histories_[{actor.id, offering_id}].remember(std::move(batch));
            }
            return response;
        });
    }

    void registerLessonsAndHomework() {
        get("/offerings/([^/]+)/lessons", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireOffering(book, actor, pathId(request));
            return rowsJson(book.lessonsForOffering(pathId(request)), lessonJson);
        });
        post("/offerings/([^/]+)/lessons", [this](const Request& request, const Actor& actor, const GradeBook&, const Json& body) {
            requireActor(actor, Role::teacher, text(body, "teacher_id"));
            return lessonJson(store_.addLesson({text(body, "lesson_id"), pathId(request), actor.id, text(body, "date"), text(body, "topic")}));
        });
        get("/lessons/([^/]+)/attendance", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::teacher);
            const auto& lesson = book.lesson(pathId(request));
            requireOffering(book, actor, lesson.offering_id);
            return rowsJson(book.attendanceForLesson(lesson.id), [](const ClassAttendanceRow& row) {
                auto result = studentJson(row.student);
                if (row.attendance) result.update(attendanceJson(*row.attendance));
                return result;
            });
        });
        get("/students/([^/]+)/attendance", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireActor(actor, Role::student, pathId(request));
            return rowsJson(book.attendanceForStudent(actor.id), [](const StudentAttendanceRow& row) {
                auto result = lessonJson(row.lesson);
                if (row.attendance) result.update(attendanceJson(*row.attendance));
                return result;
            });
        });
        post("/attendance", [this](const Request&, const Actor& actor, const GradeBook&, const Json& body) {
            requireActor(actor, Role::teacher, text(body, "teacher_id"));
            const auto status = parseField("status", text(body, "status"), parseAttendanceStatus);
            return attendanceJson(store_.recordAttendance({text(body, "lesson_id"), text(body, "student_id"), status, actor.id}));
        });
        get("/offerings/([^/]+)/homeworks", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireOffering(book, actor, pathId(request));
            return rowsJson(book.homeworksForOffering(pathId(request)), homeworkJson);
        });
        post("/offerings/([^/]+)/homeworks", [this](const Request& request, const Actor& actor, const GradeBook&, const Json& body) {
            requireActor(actor, Role::teacher, text(body, "teacher_id"));
            return homeworkJson(store_.addHomework({text(body, "homework_id"), pathId(request), actor.id,
                text(body, "title"), text(body, "description"), text(body, "due_at")}));
        });
        get("/homeworks/([^/]+)/submissions", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::teacher);
            const auto& homework = book.homework(pathId(request));
            requireOffering(book, actor, homework.offering_id);
            Json result = Json::array();
            for (const auto& row : book.homeworkRoster(homework.id)) {
                if (!row.submission) continue;
                auto item = submissionJson(homework, *row.submission);
                item.update(studentJson(row.student));
                result.push_back(std::move(item));
            }
            return result;
        });
        get("/students/([^/]+)/homeworks", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireActor(actor, Role::student, pathId(request));
            return rowsJson(book.homeworkForStudent(actor.id), [](const StudentHomeworkRow& row) {
                auto result = homeworkJson(row.homework);
                result["submission"] = row.submission ? submissionJson(row.homework, *row.submission) : Json(nullptr);
                return result;
            });
        });
        post("/homeworks/([^/]+)/submit", [this](const Request& request, const Actor& actor, const GradeBook& book, const Json& body) {
            requireActor(actor, Role::student, text(body, "student_id"));
            auto kind = text(body, "kind");
            if (kind == "file-ref") kind = "file";
            else if (kind != "text") throw ApiError(422, "请选择文本或文件引用。", "kind");
            const auto& homework = book.homework(pathId(request));
            const auto row = store_.submitHomework({homework.id, actor.id, std::move(kind), text(body, "content"),
                                                    beijingTimeNow(), std::nullopt, "", ""});
            return submissionJson(homework, row);
        });
        post("/homeworks/([^/]+)/review", [this](const Request& request, const Actor& actor, const GradeBook& book, const Json& body) {
            requireActor(actor, Role::teacher, text(body, "teacher_id"));
            const auto& homework = book.homework(pathId(request));
            const auto result = store_.reviewHomework(homework.id, text(body, "student_id"), actor.id,
                                                       inputScore(body.value("score", Json(nullptr)), "score"), text(body, "feedback", false));
            return Json{{"submission", submissionJson(homework, result.submission)}, {"grade", gradeJson(result.grade)}};
        });
    }

    void registerProfilesAndSupport() {
        get("/students/([^/]+)/profile", [](const Request& request, const Actor& actor, const GradeBook& book) {
            const auto id = pathId(request);
            const auto staff = query(request, "staff_id");
            if (staff) requireActor(actor, Role::admin, *staff);
            else if (actor.role != Role::admin) requireActor(actor, Role::student, id);
            auto result = studentJson(book.student(id));
            const auto gpa = book.projectGpa(id);
            result["gpa"] = hundredths(gpa.hundredths);
            result["missing_credits"] = listJson(gpa.missing_credit_courses);
            result["records"] = rowsJson(book.studentTimeline(id, staff), recordJson);
            return result;
        });
        post("/profile-records", [this](const Request&, const Actor& actor, const GradeBook&, const Json& body) {
            requireActor(actor, Role::admin, text(body, "staff_id"));
            const auto kind = parseField("kind", text(body, "kind"), parseStudentRecordKind);
            const auto severity = text(body, "severity", kind == StudentRecordKind::adverse);
            if (kind != StudentRecordKind::adverse && !severity.empty()) {
                throw ApiError(422, "只有不良记录需要等级。", "severity");
            }
            StudentRecord row{text(body, "record_id"), text(body, "student_id"), kind, text(body, "date"),
                              text(body, "title"), text(body, "description"), text(body, "offering_id", false),
                              std::nullopt, actor.id};
            if (!severity.empty()) row.severity = parseField("severity", severity, parseRecordSeverity);
            return recordJson(store_.addStudentRecord(std::move(row)));
        });
        get("/gpa-rank", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireRole(actor, Role::admin);
            return rowsJson(book.gpaRanking(query(request, "offering_id")), [](const GpaRankRow& row) {
                auto result = studentJson(row.student);
                result["gpa"] = hundredths(row.gpa.hundredths);
                result["total_credits"] = row.gpa.credits_hundredths
                    ? Json(static_cast<double>(*row.gpa.credits_hundredths) / 100.0) : Json(nullptr);
                result["rank"] = nullable(row.rank);
                if (!row.gpa.hundredths) {
                    result["reason"] = row.gpa.missing_credit_courses.empty() ? "no_grades" : "missing_credits";
                    result["missing_credits"] = listJson(row.gpa.missing_credit_courses);
                }
                return result;
            });
        });
        get("/adverse-rank", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireStaffQuery(request, actor);
            return rowsJson(book.adverseRanking(actor.id, query(request, "offering_id")), [](const AdverseRankRow& row) {
                auto result = studentJson(row.student);
                result["highest_severity"] = row.highest_severity ? Json(recordSeverityName(*row.highest_severity)) : Json(nullptr);
                result["count"] = row.record_count;
                return result;
            });
        });
        get("/questions", [](const Request& request, const Actor& actor, const GradeBook& book) {
            const auto status = questionFilter(query(request, "status"));
            if (actor.role == Role::teacher) {
                requireActor(actor, Role::teacher, requiredQuery(request, "teacher_id"));
                return rowsJson(book.questionsForTeacher(requiredQuery(request, "offering_id"), actor.id, status), questionJson);
            }
            requireActor(actor, Role::student, requiredQuery(request, "student_id"));
            const auto offering = query(request, "offering_id");
            if (offering) requireOffering(book, actor, *offering);
            auto rows = book.questionsForStudent(actor.id);
            rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const Question& row) {
                return (offering && row.offering_id != *offering) ||
                       (status && row.answer.has_value() != (*status == QuestionStatus::answered));
            }), rows.end());
            return rowsJson(rows, questionJson);
        });
        post("/questions", [this](const Request&, const Actor& actor, const GradeBook&, const Json& body) {
            requireActor(actor, Role::student, text(body, "student_id"));
            const auto urgent = body.find("urgent");
            if (urgent != body.end() && !urgent->is_boolean()) throw ApiError(422, "加急须为布尔字段。", "urgent");
            const bool priority = urgent != body.end() && urgent->get<bool>();
            auto result = questionJson(store_.askQuestion({newId("Q-"), text(body, "offering_id"), actor.id,
                text(body, "title"), text(body, "body"), beijingTimeNow(), std::nullopt, priority}));
            return urgent != body.end() ? withMeta(std::move(result), "双端队列", priority ? "队首插入" : "队尾插入",
                "O(1) 队列操作", "O(n)", {{"urgent", priority}}) : result;
        });
        post("/questions/([^/]+)/answer", [this](const Request& request, const Actor& actor, const GradeBook&, const Json& body) {
            requireActor(actor, Role::teacher, text(body, "teacher_id"));
            return questionJson(store_.answerQuestion(pathId(request), {actor.id, text(body, "body"), beijingTimeNow()}));
        });
        get("/tutoring", [](const Request& request, const Actor& actor, const GradeBook& book) {
            const auto offering = requiredQuery(request, "offering_id");
            if (actor.role == Role::teacher) {
                requireActor(actor, Role::teacher, requiredQuery(request, "teacher_id"));
                return rowsJson(book.tutoringForTeacher(offering, actor.id), [](const TutoringSession& row) {
                    auto result = tutoringJson(row.overview);
                    result["student_ids"] = listJson(row.student_ids);
                    return result;
                });
            }
            requireActor(actor, Role::student, requiredQuery(request, "student_id"));
            requireOffering(book, actor, offering);
            auto rows = book.tutoringForStudent(actor.id);
            rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const TutoringOverview& row) {
                return row.offering_id != offering;
            }), rows.end());
            return rowsJson(rows, tutoringJson);
        });
        post("/tutoring", [this](const Request& request, const Actor& actor, const GradeBook&, const Json& body) {
            requireActor(actor, Role::teacher, text(body, "teacher_id"));
            const auto participants = body.find("student_ids");
            if (participants == body.end() || !participants->is_array() || participants->empty() ||
                !std::all_of(participants->begin(), participants->end(), [](const Json& id) { return id.is_string(); })) {
                throw ApiError(422, "请选择至少一名参与学生。", "student_ids");
            }
            ds::SeqList<std::string> student_ids;
            for (const auto& id : *participants) student_ids.push_back(id.get<std::string>());
            const auto saved = store_.addTutoring({
                {text(body, "tutoring_id"), requiredQuery(request, "offering_id"), actor.id,
                 {text(body, "date"), text(body, "topic"), text(body, "summary")}},
                std::move(student_ids)
            });
            auto result = tutoringJson(saved.overview);
            result["student_ids"] = listJson(saved.student_ids);
            return result;
        });
    }

    void registerEvaluationsAndNotices() {
        get("/evaluations", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireActor(actor, Role::student, requiredQuery(request, "student_id"));
            const auto opening = query(request, "offering_id");
            if (opening) requireOffering(book, actor, *opening);
            auto rows = book.evaluationsForStudent(actor.id);
            rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const TeacherEvaluation& row) {
                return opening && row.offering_id != *opening;
            }), rows.end());
            return rowsJson(rows, evaluationJson);
        });
        post("/evaluations", [this](const Request&, const Actor& actor, const GradeBook&, const Json& body) {
            requireActor(actor, Role::student, text(body, "student_id"));
            const auto score = body.find("score");
            if (score == body.end() || !score->is_number_integer()) {
                throw ApiError(422, "评教分数须为 1–100 的整数。", "score");
            }
            const auto points = parseField("score", score->dump(), parseTeacherEvaluationScore);
            return evaluationJson(store_.recordTeacherEvaluation({text(body, "offering_id"), text(body, "teacher_id"),
                actor.id, points, text(body, "comment", false), beijingTimeNow()}));
        });
        get("/evaluations/rank", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireStaffQuery(request, actor);
            const auto kind = requiredQuery(request, "scope_kind");
            if (kind != "course" && kind != "offering") {
                throw ApiError(422, "统计范围须为课程或开课。", "scope_kind");
            }
            const auto scope = kind == "course" ? EvaluationScopeKind::course : EvaluationScopeKind::offering;
            return rowsJson(book.evaluationRanking(actor.id, {scope, requiredQuery(request, "scope_id")}),
                            [](const TeacherEvaluationRankRow& row) {
                auto result = teacherJson(row.summary.teacher);
                result["count"] = row.summary.count;
                result["average"] = hundredths(row.summary.average_hundredths);
                result["rank"] = nullable(row.rank);
                return result;
            });
        });
        post("/notifications/preview", [](const Request&, const Actor& actor, const GradeBook& book, const Json& body) {
            requireActor(actor, Role::admin, text(body, "staff_id"));
            const auto preview = book.previewNotification(actor.id, noticeTarget(body));
            return Json{{"teacher_count", preview.teachers}, {"student_count", preview.students},
                        {"missing_email_count", preview.missing_email}};
        });
        post("/notifications/publish", [this](const Request&, const Actor& actor, const GradeBook&, const Json& body) {
            requireActor(actor, Role::admin, text(body, "staff_id"));
            const auto notice = store_.publishNotification({newId("N-"), actor.id, text(body, "unit"), text(body, "title"),
                text(body, "body"), beijingTimeNow(), noticeTarget(body)});
            auto result = noticeJson(notice.message);
            result.update(batchesJson(notice.batches));
            return result;
        });
        get("/notifications", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireStaffQuery(request, actor);
            return rowsJson(book.notificationsPublishedBy(actor.id), noticeJson);
        });
        get("/notifications/inbox", [](const Request& request, const Actor& actor, const GradeBook& book) {
            const auto recipient = noticeRecipient(actor, requiredQuery(request, "role"), requiredQuery(request, "person_id"));
            return rowsJson(book.notificationInbox(recipient, readFilter(query(request, "status"))), [](const NotificationInboxRow& row) {
                return Json{{"notification_id", row.id}, {"unit", row.publishing_unit}, {"title", row.title},
                            {"published_at", row.published_at}, {"read_at", row.read_at.empty() ? Json(nullptr) : Json(row.read_at)}};
            });
        });
        post("/notifications/([^/]+)/open", [this](const Request& request, const Actor& actor, const GradeBook&, const Json& body) {
            const auto recipient = noticeRecipient(actor, text(body, "role"), text(body, "person_id"));
            const auto receipt = store_.openNotification(pathId(request), recipient, beijingTimeNow());
            auto result = noticeJson(receipt.message);
            result["read_at"] = receipt.delivery.read_at;
            return result;
        });
        get("/notifications/([^/]+)/deliveries", [](const Request& request, const Actor& actor, const GradeBook& book) {
            requireStaffQuery(request, actor);
            const auto& notice = book.notificationForStaff(actor.id, pathId(request));
            if (notice.message.publisher_id != actor.id) throw ApiError(403, "仅发布人可查看递送详情。");
            return rowsJson(notice.deliveries, [&](const NotificationDelivery& row) {
                const auto& person = row.recipient.role == RecipientRole::teacher
                    ? book.teacher(row.recipient.id) : book.student(row.recipient.id);
                return Json{{"role", recipientRoleName(row.recipient.role)}, {"person_id", person.id}, {"name", person.name},
                            {"email", row.email.empty() ? Json(nullptr) : Json(row.email)},
                            {"mail_status", row.email.empty() ? "skipped" : "simulated"},
                            {"reason", row.email.empty() ? Json("缺少邮箱") : Json(nullptr)},
                            {"read_at", row.read_at.empty() ? Json(nullptr) : Json(row.read_at)}};
            });
        });
    }
};

int parsePort(std::string_view option) {
    int port = 0;
    const auto result = std::from_chars(option.data(), option.data() + option.size(), port);
    if (result.ec != std::errc{} || result.ptr != option.data() + option.size() || port < 1 || port > 65535) {
        throw std::invalid_argument("PORT must be an integer between 1 and 65535");
    }
    return port;
}

std::string readFrontend(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("cannot open HTML: " + path.string());
    const std::string html{std::istreambuf_iterator<char>(input), {}};
    if (html.empty() || input.bad()) throw std::runtime_error("cannot read HTML: " + path.string());
    return html;
}

void configureLocalServer(httplib::Server& server, int port) {
    const std::string localhost = "localhost:" + std::to_string(port);
    const std::string loopback = "127.0.0.1:" + std::to_string(port);
    server.set_payload_max_length(256 * 1024);
    // 只允许一个进程监听指定端口，避免多个数据目录在同一地址交替响应。
    server.set_socket_options([](socket_t socket) {
        const int reuse_address = 1;
        ::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &reuse_address, sizeof(reuse_address));
    });
    server.set_default_headers({{"Cache-Control", "no-store"}, {"X-Content-Type-Options", "nosniff"}});
    server.set_pre_routing_handler([localhost, loopback, port](const Request& request, Response& response) {
        const auto host = request.get_header_value("Host");
        const bool default_port_host = port == 80 && (host == "localhost" || host == "127.0.0.1");
        const auto origin = request.get_header_value("Origin");
        if ((!default_port_host && host != localhost && host != loopback) ||
            (!origin.empty() && origin != "http://" + host)) {
            writeError(response, {403, "请通过本机教学工作台访问此服务。"});
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });
    server.set_error_handler([](const Request&, Response& response) {
        if (!response.body.empty()) return;
        if (response.status == 404) writeError(response, {404, "该路径不存在。"});
        else if (response.status == 413) writeError(response, {413, "请求体过大。"});
        else writeError(response, {response.status, "HTTP 请求未能完成。"});
    });
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 2 || argc > 4) {
        std::cerr << "Usage: teaching_http DATA_DIR [PORT] [HTML_FILE]\n";
        return 2;
    }
    try {
        const int port = argc >= 3 ? parsePort(argv[2]) : 8080;
        const auto html = readFrontend(argc == 4 ? argv[3] : TEACHING_FRONTEND_PATH);
        const CsvStore store(argv[1]);
        store.load();

        httplib::Server server;
        configureLocalServer(server, port);
        server.Get("/", [&html](const Request&, Response& response) { response.set_content(html, "text/html; charset=utf-8"); });
        TeachingApi api(server, store);
        api.registerRoutes();
        if (!server.bind_to_port("127.0.0.1", port)) throw std::runtime_error("could not bind to 127.0.0.1:" + std::to_string(port));
        std::cout << "Teaching workbench: http://localhost:" << port << "/\n" << std::flush;
        return server.listen_after_bind() ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
