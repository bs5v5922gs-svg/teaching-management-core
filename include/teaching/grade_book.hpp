#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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
    std::vector<std::string> student_ids;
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

struct Notification {
    NotificationMessage message;
    std::vector<NotificationDelivery> deliveries;
};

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
    std::vector<Person> teachers;
    std::vector<Person> students;
    std::vector<Course> courses;
    std::vector<Offering> offerings;
    std::vector<Assignment> assignments;
    std::vector<Enrollment> enrollments;
    std::vector<Grade> grades;
    std::vector<Lesson> lessons;
    std::vector<Attendance> attendance;
    std::vector<Homework> homeworks;
    std::vector<HomeworkSubmission> submissions;
    std::vector<Person> profile_staff;
    std::vector<StudentRecord> student_records;
    std::vector<Question> questions;
    std::vector<TutoringSession> tutoring;
    std::vector<TeacherEvaluation> teacher_evaluations;
    std::vector<NotificationContact> notification_contacts;
    std::vector<Notification> notifications;
};

// 名单包含已选课但尚无成绩记录的学生，此时 grade 为空。
struct GradeRow {
    Person student;
    std::optional<Grade> grade;
};

struct SearchResult {
    std::vector<Person> teachers;
    std::vector<Person> students;
    std::vector<Course> courses;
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

struct StudentHomeworkRow {
    Homework homework;
    std::optional<HomeworkSubmission> submission;
};

struct ProjectGpa {
    std::optional<int> hundredths;
    std::vector<std::string> missing_credit_courses;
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
    const std::vector<Offering>& offerings() const { return data_.offerings; }
    const Person& profileStaff(const std::string& id) const;
    std::vector<Offering> offeringsForTeacher(const std::string& teacher_id) const;
    std::vector<Offering> offeringsForStudent(const std::string& student_id) const;
    std::vector<Offering> offeringsForCourse(const std::string& course_id) const;
    std::vector<Person> teachersForOffering(const std::string& offering_id) const;

    // 要求学生已选课。尚无成绩记录时返回空值。
    std::optional<Grade> gradeForStudent(const std::string& offering_id,
                                         const std::string& student_id) const;
    bool homeworkManagesRegular(const std::string& offering_id, const std::string& student_id) const;

    // 按教师姓名、学生姓名或课程名称匹配非空子串，区分大小写。
    SearchResult search(std::string_view keyword) const;
    // 名单按学号排列。总评精确查询也沿用这个顺序。
    std::vector<GradeRow> roster(const std::string& offering_id) const;
    std::vector<GradeRow> findTotal(const std::string& offering_id, Score total) const;
    // 总评降序，同分按学号，未录入总评的学生排在最后。
    std::vector<GradeRow> rank(const std::string& offering_id) const;

    // 任课教师可为已选课学生录入成绩，调用成功后返回更新后的记录。
    Grade record(const std::string& offering_id, const std::string& student_id,
                 const std::string& teacher_id, const GradeChanges& changes);
    const std::vector<Grade>& grades() const { return data_.grades; }

    const Lesson& lesson(const std::string& id) const;
    std::vector<Lesson> lessonsForOffering(const std::string& offering_id) const;
    // 名单按学号排列，包括未登记考勤的选课学生。
    std::vector<ClassAttendanceRow> attendanceForLesson(const std::string& lesson_id) const;
    // 按日期和课次编号排列，包括已选教学班中尚未登记考勤的课次。
    std::vector<StudentAttendanceRow> attendanceForStudent(const std::string& student_id) const;

    Lesson addLesson(Lesson lesson);
    // 同一课次可由本班任课教师更正考勤，并保留最后一次登记的工号。
    Attendance recordAttendance(Attendance attendance);
    const std::vector<Lesson>& lessons() const { return data_.lessons; }
    const std::vector<Attendance>& attendance() const { return data_.attendance; }

    const Homework& homework(const std::string& id) const;
    std::vector<Homework> homeworksForOffering(const std::string& offering_id) const;
    std::vector<HomeworkRosterRow> homeworkRoster(const std::string& homework_id) const;
    std::vector<StudentHomeworkRow> homeworkForStudent(const std::string& student_id) const;
    Homework addHomework(Homework homework);
    HomeworkSubmission submitHomework(HomeworkSubmission submission);
    HomeworkReview reviewHomework(const std::string& homework_id, const std::string& student_id,
                                  const std::string& teacher_id, Score score, std::string feedback);
    const std::vector<Homework>& homeworks() const { return data_.homeworks; }
    const std::vector<HomeworkSubmission>& submissions() const { return data_.submissions; }

    StudentRecord addStudentRecord(StudentRecord record);
    // 提供授权工号时，查询结果才包含不良记录。
    std::vector<StudentRecord> studentRecords(
        const std::string& student_id, const std::optional<std::string>& staff_id = std::nullopt) const;
    ProjectGpa projectGpa(const std::string& student_id) const;
    // 教学班筛选限定候选学生，计算仍使用其全部符合条件的记录。
    std::vector<GpaRankRow> gpaRanking(
        const std::optional<std::string>& offering_id = std::nullopt) const;
    std::vector<AdverseRankRow> adverseRanking(
        const std::string& staff_id, const std::optional<std::string>& offering_id = std::nullopt) const;

    Question askQuestion(Question question);
    Question answerQuestion(const std::string& question_id, QuestionAnswer answer);
    const Question& questionForStudent(const std::string& question_id, const std::string& student_id) const;
    const Question& questionForTeacher(const std::string& question_id, const std::string& teacher_id) const;
    std::vector<Question> questionsForStudent(const std::string& student_id) const;
    std::vector<Question> questionsForTeacher(const std::string& offering_id, const std::string& teacher_id,
                                               std::optional<QuestionStatus> status = std::nullopt) const;

    TutoringSession addTutoring(TutoringSession session);
    TutoringSession editTutoring(const std::string& id, const std::string& teacher_id,
                                 TutoringDetails details, std::vector<std::string> student_ids);
    std::vector<TutoringOverview> tutoringForStudent(const std::string& student_id) const;
    std::vector<TutoringSession> tutoringForTeacher(const std::string& offering_id,
                                                   const std::string& teacher_id) const;

    TeacherEvaluation recordTeacherEvaluation(TeacherEvaluation evaluation);
    std::vector<TeacherEvaluation> evaluationsForStudent(const std::string& student_id) const;
    TeacherEvaluationSummary teacherEvaluationSummary(
        const std::string& teacher_id, const EvaluationScope& scope) const;
    std::vector<TeacherEvaluation> evaluationDetails(
        const std::string& staff_id, const EvaluationScope& scope) const;
    std::vector<TeacherEvaluationRankRow> evaluationRanking(
        const std::string& staff_id, const EvaluationScope& scope) const;
    std::vector<CoursePersonRow> teachersByCourse(
        const std::optional<std::string>& course_id = std::nullopt) const;
    std::vector<CoursePersonRow> studentsByCourse(
        const std::optional<std::string>& course_id = std::nullopt) const;

    NotificationPreview previewNotification(const std::string& staff_id, const NotificationTarget& target) const;
    Notification publishNotification(NotificationMessage message);
    const Notification& notificationForStaff(const std::string& staff_id, const std::string& id) const;
    std::vector<NotificationMessage> notificationsPublishedBy(const std::string& staff_id) const;
    std::vector<NotificationInboxRow> notificationInbox(
        const NotificationRecipient& recipient, std::optional<bool> read = std::nullopt) const;
    NotificationReceipt notificationMailPreview(const std::string& id, const NotificationRecipient& recipient) const;
    NotificationRead openNotification(const std::string& id, const NotificationRecipient& recipient,
                                      std::string read_at);

private:
    friend class CsvStore;
    void requireNotificationRecipient(const NotificationRecipient& recipient) const;
    void validateNotificationMessage(const NotificationMessage& message) const;
    void validateStoredNotification(Notification& row) const;
    std::vector<NotificationDelivery> buildNotificationDeliveries(const NotificationTarget& target) const;
    std::size_t notificationDeliveryIndex(const Notification& row, const NotificationRecipient& recipient) const;
    void validateTeacherEvaluation(const TeacherEvaluation& row) const;
    std::vector<Offering> evaluationOfferings(const EvaluationScope& scope) const;
    std::vector<const TeacherEvaluation*> evaluationsInOfferings(const std::vector<Offering>& offerings) const;
    std::vector<TeacherEvaluationRankRow> buildEvaluationRows(const std::vector<Offering>& offerings) const;
    std::vector<Offering> offeringsInCourseOrder(const std::optional<std::string>& course_id) const;
    void validateQuestion(const Question& row) const;
    void validateAnswer(const Question& question, const QuestionAnswer& answer) const;
    void validateTutoring(TutoringSession& row) const;
    void requireProfileStaff(const std::string& staff_id, const char* operation = "student records") const;
    void validateStudentRecord(const StudentRecord& row) const;
    std::vector<Person> rankingStudents(const std::optional<std::string>& offering_id) const;
    std::vector<GpaRankRow> buildGpaRows(const std::vector<Person>& students) const;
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
