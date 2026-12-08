#pragma once

#include "teaching/ds/avl_tree.hpp"
#include "teaching/ds/huffman_tree.hpp"
#include "teaching/ds/orthogonal_graph.hpp"
#include "teaching/ds/sparse_matrix.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace teaching {

// 教师和学生共用姓名与编号结构，分别存放在各自的表中。
struct Person {
    std::string id;
    std::string name;
};

// 课程保存基础信息，可以在不同学期或教学班多次开设。
struct Course {
    std::string id;
    std::string name;
    std::optional<int> credits_hundredths = std::nullopt;  // 例如 1.50 学分保存为 150。
};

// 开课实例对应某门课程在某个学期的一个教学班。
struct Offering {
    std::string id;
    std::string course_id;
    std::string term;
    std::string section;
};

// 任课关系。一门开课可由多名教师共同授课。
struct Assignment {
    std::string offering_id;
    std::string teacher_id;
};

// 选课关系。一名学生可参加多个开课实例。
struct Enrollment {
    std::string offering_id;
    std::string student_id;
};

// 分数以整数保存到百分位，例如 89.50 分存为 8950，便于精确比较。
class Score {
public:
    // 接受 0 至 100 分，最多两位小数。输入无效时抛出 std::invalid_argument。
    static Score parse(std::string_view value);
    std::string format() const;

    friend bool operator==(Score left, Score right) {
        return left.hundredths_ == right.hundredths_;
    }

    friend bool operator<(Score left, Score right) {
        return left.hundredths_ < right.hundredths_;
    }

private:
    friend class GradeBook;
    explicit Score(int hundredths) : hundredths_(hundredths) {}
    int hundredths_;
};

// 每个开课实例内，一名学生最多有一条成绩记录。两项分数可分别留空。
struct Grade {
    std::string offering_id;
    std::string student_id;
    std::optional<Score> regular;
    std::optional<Score> total;
    std::string recorded_by;  // 最近一次更新成绩的教师工号。

    friend bool operator==(const Grade& left, const Grade& right) {
        return std::tie(left.offering_id, left.student_id, left.regular, left.total, left.recorded_by) ==
               std::tie(right.offering_id, right.student_id, right.regular, right.total, right.recorded_by);
    }
};

struct GradeFormula { std::string offering_id, expression, updated_by, updated_at; };
struct CoursePrerequisite { std::string prereq_course_id, course_id; std::int64_t duration_terms = 1; };
struct CourseOutlineNode { std::string course_id, node_id, parent_id, title; double hours = 0; };
struct GradeRevision { std::string student_id; std::optional<Grade> before, after; };
using GradeBatch = ds::SeqList<GradeRevision>;
using ExamScores = ds::AvlMap<std::string, Score>;

struct GradeHistoryDepth { std::size_t undo_depth, redo_depth, remaining; };

class GradeHistory {
public:
    explicit GradeHistory(std::size_t capacity = 64) : stack_(capacity) {
        if (!capacity) throw std::invalid_argument("history capacity must be positive");
    }
    GradeHistoryDepth depth() const { return {stack_.leftSize(), stack_.rightSize(), stack_.remaining()}; }
    void remember(GradeBatch edit) {
        if (edit.empty()) return;
        stack_.clearRight();
        if (!stack_.remaining()) stack_.discardOldestLeft();
        stack_.pushLeft(std::move(edit));
    }
    template<class Persist>
    void restore(bool redo, Persist persist) {
        // 先准备副本。只有原子写入成功才移动两端栈顶。
        if ((redo ? stack_.rightSize() : stack_.leftSize()) == 0) {
            throw std::out_of_range(redo ? "没有可重做的成绩记录。" : "没有可撤销的成绩记录。");
        }
        GradeBatch edit = redo ? stack_.rightTop() : stack_.leftTop();
        persist(edit);
        if (redo) { stack_.popRight(); stack_.pushLeft(std::move(edit)); }
        else { stack_.popLeft(); stack_.pushRight(std::move(edit)); }
    }
private:
    ds::SharedStack<GradeBatch> stack_;
};

// requested 为 false 时保留原值。为 true 时写入 value，空值表示清空。
struct ScoreChange {
    bool requested = false;
    std::optional<Score> value;
};

struct GradeChanges {
    ScoreChange regular;
    ScoreChange total;
};

// 课次记录一次实际授课，编号在整个数据目录中唯一。
struct Lesson {
    std::string id;
    std::string offering_id;
    std::string teacher_id;
    std::string date;  // YYYY-MM-DD
    std::string topic;
};

enum class AttendanceStatus { present, late, absent, excused };

AttendanceStatus parseAttendanceStatus(std::string_view value);
std::string_view attendanceStatusName(AttendanceStatus status);

// 每个课次和学生最多对应一条考勤记录。缺少记录表示未登记。
struct Attendance {
    std::string lesson_id;
    std::string student_id;
    AttendanceStatus status;
    std::string recorded_by;
};

// 截止与提交时间统一按北京时间保存，固定格式可直接按先后比较。
struct Homework {
    std::string id;
    std::string offering_id;
    std::string teacher_id;
    std::string title;
    std::string description;
    std::string due_at;  // YYYY-MM-DD HH:MM
};

struct HomeworkSubmission {
    std::string homework_id;
    std::string student_id;
    std::string kind;  // text 或 file，后者保存路径引用。
    std::string content;
    std::string submitted_at;  // YYYY-MM-DD HH:MM:SS
    std::optional<Score> score;
    std::string feedback;
    std::string reviewed_by;
};

bool isLate(const Homework& homework, const HomeworkSubmission& submission);

struct HomeworkReview {
    HomeworkSubmission submission;
    Grade grade;
};

enum class StudentRecordKind { award, competition, exchange, adverse };
enum class RecordSeverity { mild, moderate, severe };

StudentRecordKind parseStudentRecordKind(std::string_view value);
std::string_view studentRecordKindName(StudentRecordKind value);
RecordSeverity parseRecordSeverity(std::string_view value);
std::string_view recordSeverityName(RecordSeverity value);

// 学生档案独立于教学班。只有不良记录填写严重等级。
struct StudentRecord {
    std::string id;
    std::string student_id;
    StudentRecordKind kind;
    std::string date;
    std::string title;
    std::string description;
    std::string offering_id;
    std::optional<RecordSeverity> severity;
    std::string recorded_by;
};

struct QuestionAnswer {
    std::string teacher_id;
    std::string body;
    std::string updated_at;  // 北京时间 YYYY-MM-DD HH:MM:SS
};

// 原题保留提交时的内容。答复字段为空时表示待答复。
struct Question {
    std::string id;
    std::string offering_id;
    std::string student_id;
    std::string title;
    std::string body;
    std::string submitted_at;
    std::optional<QuestionAnswer> answer;
    bool urgent = false;
};

enum class QuestionStatus { pending, answered };

struct TutoringDetails {
    std::string date;
    std::string topic;
    std::string summary;
};

// 学生查询返回此结构，完整参与名单由教师视图提供。
struct TutoringOverview {
    std::string id;
    std::string offering_id;
    std::string teacher_id;
    TutoringDetails details;
};

struct TutoringSession {
    TutoringOverview overview;
    ds::SeqList<std::string> student_ids;
};

// 每名学生对同一开课实例的同一教师保留一条最新评价。
struct TeacherEvaluation {
    std::string offering_id;
    std::string teacher_id;
    std::string student_id;
    int score;
    std::string comment;
    std::string updated_at;  // 北京时间 YYYY-MM-DD HH:MM:SS
};

int parseTeacherEvaluationScore(std::string_view value);

enum class EvaluationScopeKind { offering, course };

struct EvaluationScope {
    EvaluationScopeKind kind;
    std::string id;
};

enum class RecipientRole { teacher, student };
enum class NotificationAudience { teachers, students, both };

RecipientRole parseRecipientRole(std::string_view value);
std::string_view recipientRoleName(RecipientRole role);
NotificationAudience parseNotificationAudience(std::string_view value);
std::string_view notificationAudienceName(NotificationAudience audience);

struct NotificationRecipient {
    RecipientRole role;
    std::string id;
};

struct NotificationContact {
    NotificationRecipient recipient;
    std::string email;
};

struct NotificationTarget {
    std::string offering_id;  // 空值表示全体。
    NotificationAudience audience;
};

struct NotificationMessage {
    std::string id;
    std::string publisher_id;
    std::string publishing_unit;
    std::string title;
    std::string body;
    std::string published_at;
    NotificationTarget target;
};

// 发布时保存邮箱地址。地址为空时，模拟邮件结果为跳过。
struct NotificationDelivery {
    NotificationRecipient recipient;
    std::string email;
    std::string read_at;  // 首次阅读时间，空值表示未读。
};

struct NotificationBatch { std::size_t batch_index, front, rear, dequeued_count; };

struct Notification {
    NotificationMessage message;
    ds::SeqList<NotificationDelivery> deliveries;
    ds::SeqList<NotificationBatch> batches{};
};

ds::SeqList<NotificationBatch> notificationBatches(const Notification& notice);

struct NotificationPreview {
    std::size_t teachers = 0;
    std::size_t students = 0;
    std::size_t missing_email = 0;
};

struct NotificationInboxRow {
    std::string id;
    std::string publishing_unit;
    std::string title;
    std::string published_at;
    std::string read_at;
};

// 收件人视图仅携带本人的递送结果。
struct NotificationReceipt {
    NotificationMessage message;
    NotificationDelivery delivery;
};

struct NotificationRead {
    NotificationReceipt receipt;
    bool newly_read;
};

// 导入数据的集合，各表通过课程编号、开课编号、学号和工号关联。
struct Dataset {
    ds::SeqList<Person> teachers;
    ds::SeqList<Person> students;
    ds::SeqList<Course> courses;
    ds::SeqList<Offering> offerings;
    ds::SeqList<Assignment> assignments;
    ds::SeqList<Enrollment> enrollments;
    ds::SeqList<Grade> grades;
    ds::SeqList<Lesson> lessons;
    ds::SeqList<Attendance> attendance;
    ds::SeqList<Homework> homeworks;
    ds::SeqList<HomeworkSubmission> submissions;
    ds::SeqList<Person> profile_staff;
    ds::SeqList<StudentRecord> student_records;
    ds::SeqList<Question> questions;
    ds::SeqList<TutoringSession> tutoring;
    ds::SeqList<TeacherEvaluation> teacher_evaluations;
    ds::SeqList<NotificationContact> notification_contacts;
    ds::SeqList<Notification> notifications;
    ds::SeqList<CoursePrerequisite> prerequisites;
    ds::SeqList<GradeFormula> grade_formulas;
    ds::SeqList<CourseOutlineNode> course_outline;
};

// 名单包含已选课但尚无成绩记录的学生，此时 grade 为空。
struct GradeRow {
    Person student;
    std::optional<Grade> grade;
};

struct MergedGradeRow { std::string offering_id; GradeRow row; };
struct MergedGrades { ds::SeqList<MergedGradeRow> rows; std::size_t comparisons = 0; };
struct GradeRange { ds::SeqList<GradeRow> rows; ds::AvlStats build, query; };
struct FormulaRow { Person student; std::optional<Score> result; std::string missing; };
struct FormulaPreview {
    ds::SeqList<std::string> postfix;
    ds::SeqList<FormulaRow> rows;
    std::size_t steps = 0;
};
struct FormulaApplication { FormulaPreview preview; GradeBatch edits; };
struct GradeMatrix {
    ds::SparseMatrix<int> matrix;
    ds::SeqList<std::string> rows, columns;
    ds::SeqList<std::size_t> num, cpot;
    std::size_t steps = 0;
    bool transposed = false;
};
struct GradeDecisionTree {
    ds::HuffmanTree<std::string> tree;
    double sequential_average = 0;
};

using CurriculumGraph = ds::OrthogonalDigraph<Course, std::int64_t>;
struct CurriculumPlan { CurriculumGraph graph; CurriculumGraph::Topology topology; };
struct CurriculumSchedule { CurriculumGraph graph; CurriculumGraph::Critical schedule; };
struct CurriculumDependencies {
    ds::SeqList<std::string> prerequisites_dfs, prerequisites_bfs, unlocks_dfs, unlocks_bfs;
    ds::GraphStats stats;
};
struct LearningPath {
    ds::SeqList<std::string> path, outstanding_prerequisites;
    std::int64_t credits_hundredths = 0;
    ds::GraphStats stats;
};
struct OutlineEntry { CourseOutlineNode node; std::string first_child, next_sibling; };
struct CourseOutline {
    ds::SeqList<OutlineEntry> nodes;
    ds::SeqList<std::string> preorder, postorder, iterative_preorder, iterative_postorder;
    std::size_t visits = 0, stack_pushes = 0;
};
class PrerequisiteCycle : public std::invalid_argument {
public:
    explicit PrerequisiteCycle(ds::SeqList<std::string> courses);
    ds::SeqList<std::string> courses;
};

struct SearchResult {
    ds::SeqList<Person> teachers;
    ds::SeqList<Person> students;
    ds::SeqList<Course> courses;
};

struct ClassAttendanceRow {
    Person student;
    std::optional<Attendance> attendance;
};

struct StudentAttendanceRow {
    Lesson lesson;
    std::optional<Attendance> attendance;
};

struct HomeworkRosterRow {
    Person student;
    std::optional<HomeworkSubmission> submission;
};

struct HomeworkReviewLink { HomeworkRosterRow row; std::string previous_student_id, next_student_id; };

struct StudentHomeworkRow {
    Homework homework;
    std::optional<HomeworkSubmission> submission;
};

struct ProjectGpa {
    std::optional<int> hundredths;
    ds::SeqList<std::string> missing_credit_courses;
    std::optional<std::int64_t> credits_hundredths;
};

struct GpaRankRow {
    Person student;
    ProjectGpa gpa;
    std::optional<std::size_t> rank;
};

struct AdverseRankRow {
    Person student;
    std::optional<RecordSeverity> highest_severity;
    std::size_t record_count = 0;
};

struct TeacherEvaluationSummary {
    Person teacher;
    std::size_t count;
    std::optional<int> average_hundredths;
};

struct TeacherEvaluationRankRow {
    TeacherEvaluationSummary summary;
    std::optional<std::size_t> rank;
};

struct CoursePersonRow {
    Offering offering;
    Person person;
};

// 教学记录的内存接口，统一校验数据并提供录入、查询和排序。
class GradeBook {
public:
    // 构造时按各表主键排序，并校验唯一性及表间关联。
    explicit GradeBook(Dataset data);

    // 以下四个接口按编号精确查找。编号不存在时抛出 std::invalid_argument。
    const Person& teacher(const std::string& id) const;
    const Person& student(const std::string& id) const;
    const Course& course(const std::string& id) const;
    const Offering& offering(const std::string& id) const;
    const ds::SeqList<Offering>& offerings() const { return data_.offerings; }
    const ds::SeqList<Course>& courses() const { return data_.courses; }
    const Person& profileStaff(const std::string& id) const;
    ds::SeqList<Offering> offeringsForTeacher(const std::string& teacher_id) const;
    ds::SeqList<Offering> offeringsForStudent(const std::string& student_id) const;
    ds::SeqList<Offering> offeringsForCourse(const std::string& course_id) const;
    ds::SeqList<Person> teachersForOffering(const std::string& offering_id) const;

    // 要求学生已选课。尚无成绩记录时返回空值。
    std::optional<Grade> gradeForStudent(const std::string& offering_id,
                                         const std::string& student_id) const;
    bool homeworkManagesRegular(const std::string& offering_id, const std::string& student_id) const;

    // 按教师姓名、学生姓名或课程名称匹配非空子串，区分大小写。
    SearchResult search(std::string_view keyword) const;
    // 名单按学号排列。总评精确查询也沿用这个顺序。
    ds::SeqList<GradeRow> roster(const std::string& offering_id) const;
    ds::SeqList<GradeRow> findTotal(const std::string& offering_id, Score total) const;
    // 总评降序，同分按学号，未录入总评的学生排在最后。
    ds::SeqList<GradeRow> rank(const std::string& offering_id) const;
    MergedGrades mergeOfferingGrades(const std::string& a, const std::string& b, bool by_total = false) const;
    GradeRange gradeRange(const std::string& offering_id, Score low, Score high) const;
    GradeMatrix gradeSparseMatrix(bool transposed = false) const;
    GradeDecisionTree huffmanGradeDecisionTree(const std::optional<std::string>& offering_id = std::nullopt) const;
    std::optional<GradeFormula> gradeFormula(const std::string& offering_id, const std::string& teacher_id) const;
    GradeFormula setFormula(GradeFormula formula);
    FormulaPreview previewFormula(const std::string& offering_id, const std::string& teacher_id,
                                  const ExamScores& exams = {}, const std::optional<std::string>& expression = std::nullopt) const;
    FormulaApplication applyFormula(const std::string& offering_id, const std::string& teacher_id, const ExamScores& exams = {});
    void restoreGrades(const std::string& offering_id, const std::string& teacher_id, const GradeBatch& edits, bool redo);
    ds::SeqList<Person> rollCall(const std::string& offering_id, std::size_t offset,
                                 std::size_t count, std::size_t step = 1) const;

    // 任课教师可为已选课学生录入成绩，调用成功后返回更新后的记录。
    Grade record(const std::string& offering_id, const std::string& student_id,
                 const std::string& teacher_id, const GradeChanges& changes);
    const ds::SeqList<Grade>& grades() const { return data_.grades; }

    const Lesson& lesson(const std::string& id) const;
    ds::SeqList<Lesson> lessonsForOffering(const std::string& offering_id) const;
    // 名单按学号排列，包括未登记考勤的选课学生。
    ds::SeqList<ClassAttendanceRow> attendanceForLesson(const std::string& lesson_id) const;
    // 按日期和课次编号排列，包括已选教学班中尚未登记考勤的课次。
    ds::SeqList<StudentAttendanceRow> attendanceForStudent(const std::string& student_id) const;

    Lesson addLesson(Lesson lesson);
    // 同一课次可由本班任课教师更正考勤，并保留最后一次登记的工号。
    Attendance recordAttendance(Attendance attendance);
    const ds::SeqList<Lesson>& lessons() const { return data_.lessons; }
    const ds::SeqList<Attendance>& attendance() const { return data_.attendance; }

    const Homework& homework(const std::string& id) const;
    ds::SeqList<Homework> homeworksForOffering(const std::string& offering_id) const;
    ds::SeqList<HomeworkRosterRow> homeworkRoster(const std::string& homework_id) const;
    ds::SeqList<HomeworkReviewLink> homeworkReviewChain(const std::string& homework_id) const;
    ds::SeqList<StudentHomeworkRow> homeworkForStudent(const std::string& student_id) const;
    Homework addHomework(Homework homework);
    HomeworkSubmission submitHomework(HomeworkSubmission submission);
    HomeworkReview reviewHomework(const std::string& homework_id, const std::string& student_id,
                                  const std::string& teacher_id, Score score, std::string feedback);
    const ds::SeqList<Homework>& homeworks() const { return data_.homeworks; }
    const ds::SeqList<HomeworkSubmission>& submissions() const { return data_.submissions; }

    StudentRecord addStudentRecord(StudentRecord record);
    // 提供授权工号时，查询结果才包含不良记录。
    ds::SeqList<StudentRecord> studentRecords(
        const std::string& student_id, const std::optional<std::string>& staff_id = std::nullopt) const;
    ds::SeqList<StudentRecord> studentTimeline(
        const std::string& student_id, const std::optional<std::string>& staff_id = std::nullopt) const;
    CourseOutline courseOutline(const std::string& course_id) const;
    CoursePrerequisite addPrerequisite(CoursePrerequisite prerequisite);
    CurriculumGraph curriculumGraph() const;
    CurriculumDependencies courseDependencies(const std::string& course_id) const;
    CurriculumPlan curriculumTopologicalPlan() const;
    CurriculumSchedule curriculumCriticalPath() const;
    LearningPath shortestLearningPath(const std::string& student_id, const std::string& target_course_id) const;
    LearningPath shortestLearningPath(const ds::SeqList<std::string>& completed, const std::string& target_course_id) const;
    ProjectGpa projectGpa(const std::string& student_id) const;
    // 教学班筛选限定候选学生，计算仍使用其全部符合条件的记录。
    ds::SeqList<GpaRankRow> gpaRanking(
        const std::optional<std::string>& offering_id = std::nullopt) const;
    ds::SeqList<AdverseRankRow> adverseRanking(
        const std::string& staff_id, const std::optional<std::string>& offering_id = std::nullopt) const;

    Question askQuestion(Question question);
    Question answerQuestion(const std::string& question_id, QuestionAnswer answer);
    const Question& questionForStudent(const std::string& question_id, const std::string& student_id) const;
    const Question& questionForTeacher(const std::string& question_id, const std::string& teacher_id) const;
    ds::SeqList<Question> questionsForStudent(const std::string& student_id) const;
    ds::SeqList<Question> questionsForTeacher(const std::string& offering_id, const std::string& teacher_id,
                                               std::optional<QuestionStatus> status = std::nullopt) const;

    TutoringSession addTutoring(TutoringSession session);
    TutoringSession editTutoring(const std::string& id, const std::string& teacher_id,
                                 TutoringDetails details, ds::SeqList<std::string> student_ids);
    ds::SeqList<TutoringOverview> tutoringForStudent(const std::string& student_id) const;
    ds::SeqList<TutoringSession> tutoringForTeacher(const std::string& offering_id,
                                                   const std::string& teacher_id) const;

    TeacherEvaluation recordTeacherEvaluation(TeacherEvaluation evaluation);
    ds::SeqList<TeacherEvaluation> evaluationsForStudent(const std::string& student_id) const;
    TeacherEvaluationSummary teacherEvaluationSummary(
        const std::string& teacher_id, const EvaluationScope& scope) const;
    ds::SeqList<TeacherEvaluation> evaluationDetails(
        const std::string& staff_id, const EvaluationScope& scope) const;
    ds::SeqList<TeacherEvaluationRankRow> evaluationRanking(
        const std::string& staff_id, const EvaluationScope& scope) const;
    ds::SeqList<CoursePersonRow> teachersByCourse(
        const std::optional<std::string>& course_id = std::nullopt) const;
    ds::SeqList<CoursePersonRow> studentsByCourse(
        const std::optional<std::string>& course_id = std::nullopt) const;

    NotificationPreview previewNotification(const std::string& staff_id, const NotificationTarget& target) const;
    Notification publishNotification(NotificationMessage message);
    const Notification& notificationForStaff(const std::string& staff_id, const std::string& id) const;
    ds::SeqList<NotificationMessage> notificationsPublishedBy(const std::string& staff_id) const;
    ds::SeqList<NotificationInboxRow> notificationInbox(
        const NotificationRecipient& recipient, std::optional<bool> read = std::nullopt) const;
    NotificationReceipt notificationMailPreview(const std::string& id, const NotificationRecipient& recipient) const;
    NotificationRead openNotification(const std::string& id, const NotificationRecipient& recipient,
                                      std::string read_at);

private:
    friend class CsvStore;
    static Notification queuedNotification(NotificationMessage message, ds::SeqList<NotificationDelivery> deliveries);
    void validateAcademicData();
    void validateFormulaRecord(const GradeFormula& formula) const;
    void requireNotificationRecipient(const NotificationRecipient& recipient) const;
    void validateNotificationMessage(const NotificationMessage& message) const;
    void validateStoredNotification(Notification& row) const;
    ds::SeqList<NotificationDelivery> buildNotificationDeliveries(const NotificationTarget& target) const;
    std::size_t notificationDeliveryIndex(const Notification& row, const NotificationRecipient& recipient) const;
    void validateTeacherEvaluation(const TeacherEvaluation& row) const;
    ds::SeqList<Offering> evaluationOfferings(const EvaluationScope& scope) const;
    ds::SeqList<const TeacherEvaluation*> evaluationsInOfferings(const ds::SeqList<Offering>& offerings) const;
    ds::SeqList<TeacherEvaluationRankRow> buildEvaluationRows(const ds::SeqList<Offering>& offerings) const;
    ds::SeqList<Offering> offeringsInCourseOrder(const std::optional<std::string>& course_id) const;
    void validateQuestion(const Question& row) const;
    void validateAnswer(const Question& question, const QuestionAnswer& answer) const;
    void validateTutoring(TutoringSession& row) const;
    void requireProfileStaff(const std::string& staff_id, const char* operation = "student records") const;
    void validateStudentRecord(const StudentRecord& row) const;
    ds::SeqList<Person> rankingStudents(const std::optional<std::string>& offering_id) const;
    ds::SeqList<GpaRankRow> buildGpaRows(const ds::SeqList<Person>& students) const;
    Grade updateGrade(const std::string& offering_id, const std::string& student_id,
                      const std::string& teacher_id, const GradeChanges& changes);
    void validateHomework(const Homework& homework) const;
    void validateSubmission(const HomeworkSubmission& submission) const;
    void validateHomeworkGrades() const;
    std::optional<Score> homeworkAverage(const std::string& offering_id, const std::string& student_id,
                                        const HomeworkSubmission* revised = nullptr) const;
    void validateLesson(const Lesson& lesson) const;
    void validateAttendance(const Attendance& attendance) const;
    void requireEnrollment(const std::string& offering_id, const std::string& student_id) const;
    void requireAssignment(const std::string& offering_id, const std::string& teacher_id) const;
    Dataset data_;
};

}  // namespace teaching
