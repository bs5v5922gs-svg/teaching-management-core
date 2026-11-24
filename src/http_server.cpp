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

std::vector<Offering> visibleOfferings(const GradeBook& book, const Actor& actor) {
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
        registerCoursesAndGrades();
        registerLessonsAndHomework();
        registerProfilesAndSupport();
        registerEvaluationsAndNotices();
    }

private:
    httplib::Server& server_;
    const CsvStore& store_;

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
            std::vector<GradeRow> rows;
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
            return gradeJson(store_.record(offering_id, student_id, actor.id, changes));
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
            result["missing_credits"] = gpa.missing_credit_courses;
            result["records"] = rowsJson(book.studentRecords(id, staff), recordJson);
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
                    result["missing_credits"] = row.gpa.missing_credit_courses;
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
            return questionJson(store_.askQuestion({newId("Q-"), text(body, "offering_id"), actor.id,
                text(body, "title"), text(body, "body"), beijingTimeNow(), std::nullopt}));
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
                    result["student_ids"] = row.student_ids;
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
            const auto saved = store_.addTutoring({
                {text(body, "tutoring_id"), requiredQuery(request, "offering_id"), actor.id,
                 {text(body, "date"), text(body, "topic"), text(body, "summary")}},
                participants->get<std::vector<std::string>>()
            });
            auto result = tutoringJson(saved.overview);
            result["student_ids"] = saved.student_ids;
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
            return noticeJson(notice.message);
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
