#include "teaching/grade_book.hpp"

#include "algorithms.hpp"
#include "academic_rules.hpp"

#include <cstdint>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace teaching {
namespace {

const auto by_id = [](const auto& row) -> const std::string& { return row.id; };
// 任课表按开课编号和工号排列，选课表与成绩表按开课编号和学号排列。
const auto assignment_key = [](const Assignment& row) {
    return std::tie(row.offering_id, row.teacher_id);
};
const auto student_key = [](const auto& row) {
    return std::tie(row.offering_id, row.student_id);
};
const auto attendance_key = [](const Attendance& row) {
    return std::tie(row.lesson_id, row.student_id);
};
const auto submission_key = [](const HomeworkSubmission& row) {
    return std::tie(row.homework_id, row.student_id);
};
const auto lesson_order = [](const Lesson& left, const Lesson& right) {
    return std::tie(left.date, left.id) < std::tie(right.date, right.id);
};
const auto tutoring_key = [](const TutoringSession& row) -> const std::string& { return row.overview.id; };
const auto evaluation_key = [](const TeacherEvaluation& row) {
    return std::tie(row.offering_id, row.teacher_id, row.student_id);
};
const auto notification_key = [](const Notification& row) -> const std::string& {
    return row.message.id;
};
const auto recipient_key = [](const NotificationRecipient& recipient) {
    return std::tie(recipient.role, recipient.id);
};
const auto contact_key = [](const NotificationContact& row) { return recipient_key(row.recipient); };
const auto delivery_key = [](const NotificationDelivery& row) { return recipient_key(row.recipient); };
const auto question_order = [](const Question& left, const Question& right) {
    if (left.submitted_at != right.submitted_at) {
        return left.submitted_at > right.submitted_at;
    }
    return left.id < right.id;
};
const auto tutoring_order = [](const TutoringOverview& left, const TutoringOverview& right) {
    if (left.details.date != right.details.date) {
        return left.details.date > right.details.date;
    }
    return left.id < right.id;
};
constexpr std::string_view whitespace = " \t\r\n";
constexpr std::pair<std::string_view, AttendanceStatus> attendance_statuses[] = {
    {"present", AttendanceStatus::present},
    {"late", AttendanceStatus::late},
    {"absent", AttendanceStatus::absent},
    {"excused", AttendanceStatus::excused},
};
constexpr std::pair<std::string_view, StudentRecordKind> record_kinds[] = {
    {"award", StudentRecordKind::award},
    {"competition", StudentRecordKind::competition},
    {"exchange", StudentRecordKind::exchange},
    {"adverse", StudentRecordKind::adverse},
};
constexpr std::pair<std::string_view, RecordSeverity> record_severities[] = {
    {"mild", RecordSeverity::mild},
    {"moderate", RecordSeverity::moderate},
    {"severe", RecordSeverity::severe},
};
constexpr std::pair<std::string_view, RecipientRole> recipient_roles[] = {
    {"teacher", RecipientRole::teacher},
    {"student", RecipientRole::student},
};
constexpr std::pair<std::string_view, NotificationAudience> notification_audiences[] = {
    {"teachers", NotificationAudience::teachers},
    {"students", NotificationAudience::students},
    {"both", NotificationAudience::both},
};

template <class Enum, std::size_t N>
Enum parseRecordValue(std::string_view value, const std::pair<std::string_view, Enum> (&values)[N],
                      const char* error) {
    for (const auto& [name, member] : values) {
        if (value == name) {
            return member;
        }
    }
    throw std::invalid_argument(error);
}

template <class Enum, std::size_t N>
std::string_view recordValueName(Enum value, const std::pair<std::string_view, Enum> (&values)[N],
                                 const char* error = "invalid student record type or severity") {
    for (const auto& [name, member] : values) {
        if (value == member) {
            return name;
        }
    }
    throw std::invalid_argument(error);
}

bool includesRole(NotificationAudience audience, RecipientRole role) {
    return audience == NotificationAudience::both ||
           (audience == NotificationAudience::teachers && role == RecipientRole::teacher) ||
           (audience == NotificationAudience::students && role == RecipientRole::student);
}

void validateNotificationEmail(std::string_view email) {
    if (email.empty()) {
        return;
    }
    const auto at = email.find('@');
    if (at == std::string_view::npos || at == 0 || at + 1 == email.size() ||
        email.find('@', at + 1) != std::string_view::npos || email.find_first_of(whitespace) != std::string_view::npos) {
        throw std::invalid_argument("invalid notification email");
    }
}

template <class Rows, class Key, class Project>
auto findByKey(Rows& rows, const Key& key, Project project) {
    // 下界也可能指向下一个较大的键，精确查找还要检查相等。
    const auto position = detail::lowerBound(rows, [&](const auto& row) {
        return project(row) < key;
    });
    return position != rows.end() && project(*position) == key ? position : rows.end();
}

template <class Rows, class Project>
void sortUnique(Rows& rows, Project project, const char* label) {
    // 排序后相同主键相邻，可用一次遍历发现重复。
    detail::mergeSort(rows, [&](const auto& left, const auto& right) {
        return project(left) < project(right);
    });
    for (std::size_t index = 1; index < rows.size(); ++index) {
        if (project(rows[index - 1]) == project(rows[index])) {
            throw std::invalid_argument(std::string("duplicate ") + label);
        }
    }
}

template <class T, class Project = decltype(by_id)>
const T& requireId(const ds::SeqList<T>& rows, const std::string& id, const char* label, Project project = by_id) {
    const auto position = findByKey(rows, id, project);
    if (position == rows.end()) {
        throw std::invalid_argument(std::string("unknown ") + label + ": " + id);
    }
    return *position;
}

template <class T>
void validateNames(const ds::SeqList<T>& rows, const char* label) {
    for (const auto& row : rows) {
        if (row.id.empty() || row.name.empty()) {
            throw std::invalid_argument(std::string(label) + " requires an ID and name");
        }
    }
}

template <class T>
ds::SeqList<T> matchNames(const ds::SeqList<T>& rows, const detail::SubstringMatcher& matcher) {
    ds::SeqList<T> matches;
    for (const auto& row : rows) {
        if (matcher.matches(row.name)) {
            matches.push_back(row);
        }
    }
    return matches;
}

bool isDigit(char character) {
    return character >= '0' && character <= '9';
}

int datePart(std::string_view digits) {
    int value = 0;
    for (const char digit : digits) {
        if (!isDigit(digit)) {
            throw std::invalid_argument("date or time contains a non-digit");
        }
        value = value * 10 + (digit - '0');
    }
    return value;
}

void validateDate(std::string_view date, const char* label = "lesson date") {
    if (date.size() != 10 || date[4] != '-' || date[7] != '-') {
        throw std::invalid_argument(std::string(label) + " must be YYYY-MM-DD");
    }
    const int year = datePart(date.substr(0, 4));
    const int month = datePart(date.substr(5, 2));
    const int day = datePart(date.substr(8, 2));
    if (year == 0 || month < 1 || month > 12 || day < 1) {
        throw std::invalid_argument(std::string(label) + " is not a valid calendar date");
    }
    constexpr int days_by_month[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap_year = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    const int month_length = days_by_month[month - 1] + (month == 2 && leap_year ? 1 : 0);
    if (day > month_length) {
        throw std::invalid_argument(std::string(label) + " is not a valid calendar date");
    }
}

void validateTimestamp(std::string_view timestamp, bool seconds, const char* label = nullptr) {
    const auto name = label ? label : seconds ? "submission time" : "deadline";
    if (timestamp.size() != (seconds ? 19u : 16u) || timestamp[10] != ' ' ||
        timestamp[13] != ':' || (seconds && timestamp[16] != ':')) {
        throw std::invalid_argument(std::string(name) +
                                    (seconds ? " must be YYYY-MM-DD HH:MM:SS" : " must be YYYY-MM-DD HH:MM"));
    }
    validateDate(timestamp.substr(0, 10));
    if (datePart(timestamp.substr(11, 2)) > 23 || datePart(timestamp.substr(14, 2)) > 59 ||
        (seconds && datePart(timestamp.substr(17, 2)) > 59)) {
        throw std::invalid_argument("invalid time of day");
    }
}

int roundedAverage(std::int64_t sum, std::int64_t count) {
    // 分数非负。在整数百分位上做四舍五入，避免浮点误差。
    return static_cast<int>((sum + count / 2) / count);
}

// 候选人已按编号排列。稳定排序保留并列组内的顺序，缺少分数时留空名次。
template <class Row, class Points>
void rankByRoundedPoints(ds::SeqList<Row>& rows, Points points) {
    detail::mergeSort(rows, [&](const Row& left, const Row& right) {
        return points(right) < points(left);
    });
    for (std::size_t i = 0; i < rows.size() && points(rows[i]); ++i) {
        if (i > 0 && points(rows[i - 1]) == points(rows[i])) {
            rows[i].rank = rows[i - 1].rank;
        } else {
            rows[i].rank = i + 1;
        }
    }
}


}  // namespace

Score Score::parse(std::string_view value) {
    const auto invalid = [] {
        return std::invalid_argument("score must be between 0 and 100, with at most two decimal places");
    };
    std::size_t index = 0;
    int whole = 0;
    while (index < value.size() && isDigit(value[index])) {
        whole = 10 * whole + (value[index++] - '0');
        if (whole > 100) {
            throw invalid();
        }
    }
    if (index == 0) {
        throw invalid();
    }

    // 分别累加十分位和百分位，全程使用整数以避免浮点误差。
    int hundredths = whole * 100;
    if (index < value.size()) {
        if (value[index++] != '.' || index == value.size() || !isDigit(value[index])) {
            throw invalid();
        }
        hundredths += 10 * (value[index++] - '0');
        if (index < value.size() && isDigit(value[index])) {
            hundredths += value[index++] - '0';
        }
    }
    if (index != value.size() || hundredths > 10000) {
        throw invalid();
    }
    return Score(hundredths);
}

std::string Score::format() const {
    const int fraction = hundredths_ % 100;
    return std::to_string(hundredths_ / 100) + "." +
           (fraction < 10 ? "0" : "") + std::to_string(fraction);
}

AttendanceStatus parseAttendanceStatus(std::string_view value) {
    for (const auto& [name, status] : attendance_statuses) {
        if (value == name) {
            return status;
        }
    }
    throw std::invalid_argument("attendance status must be present, late, absent or excused");
}

std::string_view attendanceStatusName(AttendanceStatus status) {
    for (const auto& [name, candidate] : attendance_statuses) {
        if (status == candidate) {
            return name;
        }
    }
    throw std::invalid_argument("invalid attendance status");
}

bool isLate(const Homework& homework, const HomeworkSubmission& submission) {
    // 截止分钟对应的秒为 00。恰好在截止时刻提交仍视为按时。
    return submission.submitted_at > homework.due_at + ":00";
}

StudentRecordKind parseStudentRecordKind(std::string_view value) {
    return parseRecordValue(value, record_kinds, "record type must be award, competition, exchange or adverse");
}

std::string_view studentRecordKindName(StudentRecordKind value) {
    return recordValueName(value, record_kinds);
}

RecordSeverity parseRecordSeverity(std::string_view value) {
    return parseRecordValue(value, record_severities, "record severity must be mild, moderate or severe");
}

std::string_view recordSeverityName(RecordSeverity value) {
    return recordValueName(value, record_severities);
}

RecipientRole parseRecipientRole(std::string_view value) {
    return parseRecordValue(value, recipient_roles, "recipient role must be teacher or student");
}

std::string_view recipientRoleName(RecipientRole role) {
    return recordValueName(role, recipient_roles, "invalid notification recipient role");
}

NotificationAudience parseNotificationAudience(std::string_view value) {
    return parseRecordValue(value, notification_audiences, "audience must be teachers, students or both");
}

std::string_view notificationAudienceName(NotificationAudience audience) {
    return recordValueName(audience, notification_audiences, "invalid notification audience");
}

GradeBook::GradeBook(Dataset data) : data_(std::move(data)) {
    // 先建立有序表，后续可以用二分查找验证各条记录的关联。
    sortUnique(data_.teachers, by_id, "teacher ID");
    sortUnique(data_.students, by_id, "student ID");
    sortUnique(data_.courses, by_id, "course ID");
    sortUnique(data_.offerings, by_id, "offering ID");
    sortUnique(data_.assignments, assignment_key, "teaching assignment");
    sortUnique(data_.enrollments, student_key, "enrollment");
    sortUnique(data_.grades, student_key, "grade");
    sortUnique(data_.lessons, by_id, "lesson ID");
    sortUnique(data_.attendance, attendance_key, "attendance record");
    sortUnique(data_.homeworks, by_id, "homework ID");
    sortUnique(data_.submissions, submission_key, "homework submission");
    sortUnique(data_.profile_staff, by_id, "profile staff ID");
    sortUnique(data_.student_records, by_id, "student record ID");
    sortUnique(data_.questions, by_id, "question ID");
    sortUnique(data_.tutoring, tutoring_key, "tutoring ID");
    sortUnique(data_.teacher_evaluations, evaluation_key, "teacher evaluation");
    sortUnique(data_.notification_contacts, contact_key, "notification contact");
    sortUnique(data_.notifications, notification_key, "notification ID");
    validateNames(data_.teachers, "teacher");
    validateNames(data_.students, "student");
    validateNames(data_.courses, "course");
    validateNames(data_.profile_staff, "profile staff");
    for (const auto& row : data_.courses) {
        if (row.credits_hundredths && *row.credits_hundredths <= 0) {
            throw std::invalid_argument("course credits must be positive: " + row.id);
        }
    }

    // 开课编号唯一之外，同一课程、学期和教学班的组合也必须唯一。
    ds::AvlSet<std::tuple<std::string, std::string, std::string>> sections;
    for (const auto& row : data_.offerings) {
        if (row.id.empty() || row.term.empty() || row.section.empty()) {
            throw std::invalid_argument("offering requires an ID, term and section");
        }
        course(row.course_id);
        if (!sections.emplace(row.course_id, row.term, row.section).second) {
            throw std::invalid_argument("duplicate section for the same course and term");
        }
    }
    for (const auto& row : data_.assignments) {
        offering(row.offering_id);
        teacher(row.teacher_id);
    }
    for (const auto& row : data_.enrollments) {
        offering(row.offering_id);
        student(row.student_id);
    }
    for (const auto& row : data_.grades) {
        requireEnrollment(row.offering_id, row.student_id);
        requireAssignment(row.offering_id, row.recorded_by);
    }
    for (const auto& row : data_.lessons) {
        validateLesson(row);
    }
    for (const auto& row : data_.attendance) {
        validateAttendance(row);
    }
    for (const auto& row : data_.homeworks) {
        validateHomework(row);
    }
    for (const auto& row : data_.submissions) {
        validateSubmission(row);
    }
    validateHomeworkGrades();
    for (const auto& row : data_.student_records) {
        validateStudentRecord(row);
    }
    for (const auto& row : data_.questions) {
        validateQuestion(row);
    }
    for (auto& row : data_.tutoring) {
        validateTutoring(row);
    }
    for (const auto& row : data_.teacher_evaluations) {
        validateTeacherEvaluation(row);
    }
    for (const auto& row : data_.notification_contacts) {
        requireNotificationRecipient(row.recipient);
        validateNotificationEmail(row.email);
    }
    for (auto& row : data_.notifications) {
        validateStoredNotification(row);
    }
    validateAcademicData();
}

const Person& GradeBook::teacher(const std::string& id) const {
    return requireId(data_.teachers, id, "teacher");
}

const Person& GradeBook::student(const std::string& id) const {
    return requireId(data_.students, id, "student");
}

const Course& GradeBook::course(const std::string& id) const {
    return requireId(data_.courses, id, "course");
}

const Offering& GradeBook::offering(const std::string& id) const {
    return requireId(data_.offerings, id, "offering");
}

const Person& GradeBook::profileStaff(const std::string& id) const {
    return requireId(data_.profile_staff, id, "profile staff");
}

ds::SeqList<Offering> GradeBook::offeringsForTeacher(const std::string& teacher_id) const {
    teacher(teacher_id);
    ds::SeqList<Offering> matches;
    for (const auto& row : data_.assignments) {
        if (row.teacher_id == teacher_id) {
            matches.push_back(offering(row.offering_id));
        }
    }
    return matches;
}

ds::SeqList<Offering> GradeBook::offeringsForStudent(const std::string& student_id) const {
    student(student_id);
    ds::SeqList<Offering> matches;
    for (const auto& row : data_.enrollments) {
        if (row.student_id == student_id) {
            matches.push_back(offering(row.offering_id));
        }
    }
    return matches;
}

ds::SeqList<Offering> GradeBook::offeringsForCourse(const std::string& course_id) const {
    course(course_id);
    ds::SeqList<Offering> matches;
    for (const auto& row : data_.offerings) {
        if (row.course_id == course_id) {
            matches.push_back(row);
        }
    }
    return matches;
}

ds::SeqList<Person> GradeBook::teachersForOffering(const std::string& offering_id) const {
    offering(offering_id);
    ds::SeqList<Person> matches;
    auto row = detail::lowerBound(data_.assignments, [&](const auto& assignment) {
        return assignment.offering_id < offering_id;
    });
    for (; row != data_.assignments.end() && row->offering_id == offering_id; ++row) {
        matches.push_back(teacher(row->teacher_id));
    }
    return matches;
}

std::optional<Grade> GradeBook::gradeForStudent(const std::string& offering_id,
                                                const std::string& student_id) const {
    requireEnrollment(offering_id, student_id);
    const auto position = findByKey(data_.grades, std::tie(offering_id, student_id), student_key);
    return position == data_.grades.end() ? std::nullopt : std::optional<Grade>(*position);
}

bool GradeBook::homeworkManagesRegular(const std::string& offering_id, const std::string& student_id) const {
    return homeworkAverage(offering_id, student_id).has_value();
}

SearchResult GradeBook::search(std::string_view keyword) const {
    if (keyword.empty()) {
        throw std::invalid_argument("search keyword must be nonempty");
    }
    const detail::SubstringMatcher matcher(keyword);
    return {matchNames(data_.teachers, matcher), matchNames(data_.students, matcher),
            matchNames(data_.courses, matcher)};
}

ds::SeqList<GradeRow> GradeBook::roster(const std::string& offering_id) const {
    offering(offering_id);
    ds::SeqList<GradeRow> rows;
    // 在两张有序表中定位该开课的首行，再按学号同时推进。
    auto enrollment = detail::lowerBound(data_.enrollments, [&](const Enrollment& row) {
        return row.offering_id < offering_id;
    });
    auto grade = detail::lowerBound(data_.grades, [&](const Grade& row) {
        return row.offering_id < offering_id;
    });
    for (; enrollment != data_.enrollments.end() && enrollment->offering_id == offering_id;
         ++enrollment) {
        // 选课表是名单的依据，尚未录入成绩的学生也会出现在结果中。
        std::optional<Grade> value;
        if (grade != data_.grades.end() && grade->offering_id == offering_id &&
            grade->student_id == enrollment->student_id) {
            value = *grade++;
        }
        rows.push_back({student(enrollment->student_id), std::move(value)});
    }
    return rows;
}

ds::SeqList<GradeRow> GradeBook::findTotal(const std::string& offering_id, Score total) const {
    ds::SeqList<GradeRow> matches;
    for (auto& row : roster(offering_id)) {
        if (row.grade && row.grade->total == total) {
            matches.push_back(std::move(row));
        }
    }
    return matches;
}

ds::SeqList<GradeRow> GradeBook::rank(const std::string& offering_id) const {
    auto rows = roster(offering_id);
    // 名单已按学号排列，稳定排序会保留同分学生的学号顺序。
    detail::mergeSort(rows, [](const GradeRow& left, const GradeRow& right) {
        const auto left_score = left.grade ? left.grade->total : std::nullopt;
        const auto right_score = right.grade ? right.grade->total : std::nullopt;
        // 空 optional 小于任意有效分数，降序时空分自然排在 0 分之后。
        return right_score < left_score;
    });
    return rows;
}

Grade GradeBook::record(const std::string& offering_id, const std::string& student_id,
                        const std::string& teacher_id, const GradeChanges& changes) {
    requireEnrollment(offering_id, student_id);
    requireAssignment(offering_id, teacher_id);
    if (changes.regular.requested && homeworkAverage(offering_id, student_id)) {
        throw std::invalid_argument("regular grade is calculated from reviewed homework");
    }
    return updateGrade(offering_id, student_id, teacher_id, changes);
}

Grade GradeBook::updateGrade(const std::string& offering_id, const std::string& student_id,
                             const std::string& teacher_id, const GradeChanges& changes) {
    if (!changes.regular.requested && !changes.total.requested) {
        throw std::invalid_argument("specify a regular or total score to update");
    }

    // 开课编号与学号共同定位成绩，下界也是新记录插入后仍保持有序的位置。
    const auto key = std::tie(offering_id, student_id);
    const auto position = detail::lowerBound(data_.grades, [&](const Grade& row) {
        return student_key(row) < key;
    });
    const bool exists = position != data_.grades.end() && student_key(*position) == key;
    Grade updated{offering_id, student_id, std::nullopt, std::nullopt, teacher_id};
    // 更新从原分数开始，只覆盖本次明确提交的字段。
    if (exists) {
        updated.regular = position->regular;
        updated.total = position->total;
    }
    if (changes.regular.requested) {
        updated.regular = changes.regular.value;
    }
    if (changes.total.requested) {
        updated.total = changes.total.value;
    }

    Grade result = updated;
    if (exists) {
        *position = std::move(updated);
    } else {
        data_.grades.insert(position, std::move(updated));
    }
    return result;
}

const Lesson& GradeBook::lesson(const std::string& id) const {
    return requireId(data_.lessons, id, "lesson");
}

ds::SeqList<Lesson> GradeBook::lessonsForOffering(const std::string& offering_id) const {
    offering(offering_id);
    ds::SeqList<Lesson> lessons;
    for (const auto& row : data_.lessons) {
        if (row.offering_id == offering_id) {
            lessons.push_back(row);
        }
    }
    detail::mergeSort(lessons, lesson_order);
    return lessons;
}

ds::SeqList<ClassAttendanceRow> GradeBook::attendanceForLesson(const std::string& lesson_id) const {
    const auto& offering_id = lesson(lesson_id).offering_id;
    const auto& records = data_.attendance;
    auto enrollment = detail::lowerBound(data_.enrollments, [&](const Enrollment& row) {
        return row.offering_id < offering_id;
    });
    auto attendance = detail::lowerBound(records, [&](const Attendance& row) {
        return row.lesson_id < lesson_id;
    });

    // 两张表在当前课次对应的范围内均按学号有序，可直接合并。
    ds::SeqList<ClassAttendanceRow> rows;
    for (; enrollment != data_.enrollments.end() && enrollment->offering_id == offering_id;
         ++enrollment) {
        std::optional<Attendance> value;
        if (attendance != records.end() && attendance->lesson_id == lesson_id &&
            attendance->student_id == enrollment->student_id) {
            value = *attendance++;
        }
        rows.push_back({student(enrollment->student_id), std::move(value)});
    }
    return rows;
}

ds::SeqList<StudentAttendanceRow> GradeBook::attendanceForStudent(const std::string& student_id) const {
    student(student_id);
    ds::SeqList<StudentAttendanceRow> rows;
    for (const auto& row : data_.lessons) {
        const auto enrollment = findByKey(
            data_.enrollments, std::tie(row.offering_id, student_id), student_key);
        if (enrollment == data_.enrollments.end()) {
            continue;
        }
        const auto attendance = findByKey(
            data_.attendance, std::tie(row.id, student_id), attendance_key);
        rows.push_back({row, attendance == data_.attendance.end()
                                 ? std::nullopt : std::optional<Attendance>(*attendance)});
    }
    detail::mergeSort(rows, [](const StudentAttendanceRow& left, const StudentAttendanceRow& right) {
        return lesson_order(left.lesson, right.lesson);
    });
    return rows;
}

Lesson GradeBook::addLesson(Lesson row) {
    validateLesson(row);
    const auto position = detail::lowerBound(data_.lessons, [&](const Lesson& existing) {
        return existing.id < row.id;
    });
    if (position != data_.lessons.end() && position->id == row.id) {
        throw std::invalid_argument("duplicate lesson ID: " + row.id);
    }
    data_.lessons.insert(position, row);
    return row;
}

Attendance GradeBook::recordAttendance(Attendance row) {
    validateAttendance(row);
    auto& records = data_.attendance;
    const auto key = attendance_key(row);
    const auto position = detail::lowerBound(records, [&](const Attendance& existing) {
        return attendance_key(existing) < key;
    });
    // 同一课次和学生再次登记时更新原记录，新记录按主键插入。
    if (position != records.end() && attendance_key(*position) == key) {
        position->recorded_by = row.recorded_by;
        position->status = row.status;
    } else {
        records.insert(position, row);
    }
    return row;
}

const Homework& GradeBook::homework(const std::string& id) const {
    return requireId(data_.homeworks, id, "homework");
}

ds::SeqList<Homework> GradeBook::homeworksForOffering(const std::string& offering_id) const {
    offering(offering_id);
    ds::SeqList<Homework> rows;
    for (const auto& row : data_.homeworks) {
        if (row.offering_id == offering_id) {
            rows.push_back(row);
        }
    }
    detail::mergeSort(rows, [](const Homework& left, const Homework& right) {
        return std::tie(left.due_at, left.id) < std::tie(right.due_at, right.id);
    });
    return rows;
}

ds::SeqList<HomeworkRosterRow> GradeBook::homeworkRoster(const std::string& homework_id) const {
    const auto& work = homework(homework_id);
    const auto& submissions = data_.submissions;
    auto submission = detail::lowerBound(submissions, [&](const HomeworkSubmission& row) {
        return row.homework_id < homework_id;
    });
    // 作业名单以选课为准，按学号同时扫描该作业的提交记录。
    ds::SeqList<HomeworkRosterRow> result;
    for (auto& row : roster(work.offering_id)) {
        std::optional<HomeworkSubmission> value;
        if (submission != submissions.end() && submission->homework_id == homework_id &&
            submission->student_id == row.student.id) {
            value = *submission++;
        }
        result.push_back({std::move(row.student), std::move(value)});
    }
    return result;
}

ds::SeqList<StudentHomeworkRow> GradeBook::homeworkForStudent(const std::string& student_id) const {
    student(student_id);
    ds::SeqList<StudentHomeworkRow> rows;
    for (const auto& work : data_.homeworks) {
        if (findByKey(data_.enrollments, std::tie(work.offering_id, student_id), student_key) ==
            data_.enrollments.end()) {
            continue;
        }
        const auto submission = findByKey(
            data_.submissions, std::tie(work.id, student_id), submission_key);
        rows.push_back({work, submission == data_.submissions.end()
                                 ? std::nullopt : std::optional<HomeworkSubmission>(*submission)});
    }
    detail::mergeSort(rows, [](const StudentHomeworkRow& left, const StudentHomeworkRow& right) {
        return std::tie(left.homework.due_at, left.homework.id) <
               std::tie(right.homework.due_at, right.homework.id);
    });
    return rows;
}

Homework GradeBook::addHomework(Homework row) {
    validateHomework(row);
    const auto position = detail::lowerBound(data_.homeworks, [&](const Homework& existing) {
        return existing.id < row.id;
    });
    if (position != data_.homeworks.end() && position->id == row.id) {
        throw std::invalid_argument("duplicate homework ID: " + row.id);
    }
    data_.homeworks.insert(position, row);
    return row;
}

HomeworkSubmission GradeBook::submitHomework(HomeworkSubmission row) {
    if (row.score || !row.feedback.empty() || !row.reviewed_by.empty()) {
        throw std::invalid_argument("a submission cannot include a review");
    }
    validateSubmission(row);
    auto& submissions = data_.submissions;
    const auto key = submission_key(row);
    const auto position = detail::lowerBound(submissions, [&](const HomeworkSubmission& existing) {
        return submission_key(existing) < key;
    });
    HomeworkSubmission result = row;
    if (position != submissions.end() && submission_key(*position) == key) {
        if (position->score) {
            throw std::invalid_argument("reviewed homework cannot be resubmitted");
        }
        if (row.submitted_at < position->submitted_at) {
            throw std::invalid_argument("submission is older than the current submission");
        }
        *position = std::move(row);
    } else {
        submissions.insert(position, std::move(row));
    }
    return result;
}

HomeworkReview GradeBook::reviewHomework(const std::string& homework_id, const std::string& student_id,
                                         const std::string& teacher_id, Score score, std::string feedback) {
    const auto& work = homework(homework_id);
    if (work.teacher_id != teacher_id) {
        throw std::invalid_argument("only the homework creator can review it");
    }
    requireEnrollment(work.offering_id, student_id);
    const auto position = findByKey(data_.submissions, std::tie(homework_id, student_id), submission_key);
    if (position == data_.submissions.end()) {
        throw std::invalid_argument("student has not submitted this homework");
    }
    auto updated = *position;
    updated.score = score;
    updated.feedback = std::move(feedback);
    updated.reviewed_by = teacher_id;

    // 用本次分数替换旧分数参与计算，更新平时分后再提交内存中的批改结果。
    const auto average = homeworkAverage(work.offering_id, student_id, &updated);
    auto result = updated;
    auto grade = updateGrade(work.offering_id, student_id, teacher_id, {{true, average}, {}});
    *position = std::move(updated);
    return {std::move(result), std::move(grade)};
}

std::optional<Score> GradeBook::homeworkAverage(const std::string& offering_id,
                                                const std::string& student_id,
                                                const HomeworkSubmission* revised) const {
    std::int64_t sum = 0;
    std::int64_t count = 0;
    for (const auto& work : data_.homeworks) {
        if (work.offering_id != offering_id) {
            continue;
        }
        const auto position = findByKey(data_.submissions, std::tie(work.id, student_id), submission_key);
        if (position == data_.submissions.end()) {
            continue;
        }
        const auto& score = revised && revised->homework_id == work.id ? revised->score : position->score;
        if (score) {
            sum += score->hundredths_;
            ++count;
        }
    }
    if (count == 0) {
        return std::nullopt;
    }
    return Score(roundedAverage(sum, count));
}

void GradeBook::validateHomework(const Homework& row) const {
    if (row.id.find_first_not_of(" \t\r\n") == std::string::npos ||
        row.title.find_first_not_of(" \t\r\n") == std::string::npos) {
        throw std::invalid_argument("homework requires a nonempty ID and title");
    }
    validateTimestamp(row.due_at, false);
    requireAssignment(row.offering_id, row.teacher_id);
}

void GradeBook::validateSubmission(const HomeworkSubmission& row) const {
    const auto& work = homework(row.homework_id);
    requireEnrollment(work.offering_id, row.student_id);
    if ((row.kind != "text" && row.kind != "file") ||
        row.content.find_first_not_of(" \t\r\n") == std::string::npos) {
        throw std::invalid_argument("submission requires nonempty text or a file reference");
    }
    validateTimestamp(row.submitted_at, true);
    if (row.score ? row.reviewed_by != work.teacher_id : !row.reviewed_by.empty() || !row.feedback.empty()) {
        throw std::invalid_argument("invalid homework review for " + row.homework_id);
    }
}

void GradeBook::validateHomeworkGrades() const {
    struct Scores {
        std::int64_t sum = 0;
        std::int64_t count = 0;
    };
    // 按开课和学号聚合已批改作业，一次扫描即可校验所有自动平时分。
    ds::AvlMap<std::pair<std::string, std::string>, Scores> aggregates;
    for (const auto& row : data_.submissions) {
        if (row.score) {
            auto& scores = aggregates[{homework(row.homework_id).offering_id, row.student_id}];
            scores.sum += row.score->hundredths_;
            ++scores.count;
        }
    }
    for (const auto& [key, scores] : aggregates) {
        const auto grade = gradeForStudent(key.first, key.second);
        if (!grade || !(grade->regular == Score(roundedAverage(scores.sum, scores.count)))) {
            throw std::invalid_argument("regular grade does not match reviewed homework for " + key.second);
        }
    }
}

StudentRecord GradeBook::addStudentRecord(StudentRecord row) {
    requireProfileStaff(row.recorded_by);
    validateStudentRecord(row);
    auto& records = data_.student_records;
    const auto position = detail::lowerBound(records, [&](const StudentRecord& existing) {
        return existing.id < row.id;
    });
    if (position != records.end() && position->id == row.id) {
        throw std::invalid_argument("duplicate student record ID: " + row.id);
    }
    records.insert(position, row);
    return row;
}

ds::SeqList<StudentRecord> GradeBook::studentRecords(
    const std::string& student_id, const std::optional<std::string>& staff_id) const {
    if (staff_id) {
        requireProfileStaff(*staff_id);
    }
    student(student_id);
    ds::SeqList<StudentRecord> rows;
    for (const auto& row : data_.student_records) {
        if (row.student_id == student_id && (staff_id || row.kind != StudentRecordKind::adverse)) {
            rows.push_back(row);
            if (!staff_id) {
                rows.back().recorded_by.clear();
            }
        }
    }
    detail::mergeSort(rows, [](const StudentRecord& left, const StudentRecord& right) {
        if (left.date != right.date) {
            return left.date > right.date;
        }
        return left.id < right.id;
    });
    return rows;
}

ProjectGpa GradeBook::projectGpa(const std::string& student_id) const {
    return buildGpaRows({student(student_id)}).front().gpa;
}

ds::SeqList<Person> GradeBook::rankingStudents(const std::optional<std::string>& offering_id) const {
    if (!offering_id) {
        return data_.students;
    }
    ds::SeqList<Person> students;
    for (auto& row : roster(*offering_id)) {
        students.push_back(std::move(row.student));
    }
    return students;
}

ds::SeqList<GpaRankRow> GradeBook::buildGpaRows(const ds::SeqList<Person>& students) const {
    ds::AvlMap<std::string, ds::AvlMap<std::string, Score>> totals;
    for (const auto& student : students) {
        totals.try_emplace(student.id);
    }
    for (const auto& grade : data_.grades) {
        const auto student = totals.find(grade.student_id);
        if (!grade.total || student == totals.end()) {
            continue;
        }
        // 项目规则按课程编号合并重复修读，保留最高总评。
        auto& best = student->second;
        const auto& course_id = offering(grade.offering_id).course_id;
        const auto [position, inserted] = best.try_emplace(course_id, *grade.total);
        if (!inserted && position->second < *grade.total) {
            position->second = *grade.total;
        }
    }

    ds::SeqList<GpaRankRow> rows;
    for (const auto& student : students) {
        ProjectGpa gpa;
        std::int64_t weighted_points = 0;
        std::int64_t total_credits = 0;
        for (const auto& [course_id, score] : totals.at(student.id)) {
            const auto& credits = course(course_id).credits_hundredths;
            if (!credits) {
                gpa.missing_credit_courses.push_back(course_id);
                continue;
            }
            weighted_points += static_cast<std::int64_t>(detail::gradeTiers[detail::gradeTier(score.hundredths_)].points) * *credits;
            total_credits += *credits;
        }
        // 缺少任一门有效课程学分时，保留缺项说明，避免输出部分绩点。
        if (total_credits > 0 && gpa.missing_credit_courses.empty()) {
            gpa.hundredths = roundedAverage(weighted_points, total_credits);
            gpa.credits_hundredths = total_credits;
        }
        rows.push_back({student, std::move(gpa), std::nullopt});
    }
    return rows;
}

ds::SeqList<GpaRankRow> GradeBook::gpaRanking(const std::optional<std::string>& offering_id) const {
    auto rows = buildGpaRows(rankingStudents(offering_id));
    rankByRoundedPoints(rows, [](const GpaRankRow& row) {
        return row.gpa.hundredths;
    });
    return rows;
}

ds::SeqList<AdverseRankRow> GradeBook::adverseRanking(
    const std::string& staff_id, const std::optional<std::string>& offering_id) const {
    requireProfileStaff(staff_id);
    struct Summary {
        std::optional<RecordSeverity> highest;
        std::size_t count = 0;
    };
    ds::AvlMap<std::string, Summary> summaries;
    for (const auto& row : data_.student_records) {
        if (row.kind == StudentRecordKind::adverse) {
            auto& summary = summaries[row.student_id];
            if (summary.highest < row.severity) {
                summary.highest = row.severity;
            }
            ++summary.count;
        }
    }

    ds::SeqList<AdverseRankRow> rows;
    for (auto& student : rankingStudents(offering_id)) {
        const auto found = summaries.find(student.id);
        const auto summary = found == summaries.end() ? Summary{} : found->second;
        rows.push_back({std::move(student), summary.highest, summary.count});
    }
    detail::mergeSort(rows, [](const AdverseRankRow& left, const AdverseRankRow& right) {
        return std::tie(right.highest_severity, right.record_count) <
               std::tie(left.highest_severity, left.record_count);
    });
    return rows;
}

void GradeBook::requireProfileStaff(const std::string& staff_id, const char* operation) const {
    if (findByKey(data_.profile_staff, staff_id, by_id) == data_.profile_staff.end()) {
        throw std::invalid_argument(std::string("staff ID is not authorized for ") + operation + ": " + staff_id);
    }
}

void GradeBook::validateStudentRecord(const StudentRecord& row) const {
    student(row.student_id);
    studentRecordKindName(row.kind);
    if (row.id.find_first_not_of(whitespace) == std::string::npos ||
        row.title.find_first_not_of(whitespace) == std::string::npos ||
        row.description.find_first_not_of(whitespace) == std::string::npos ||
        row.recorded_by.find_first_not_of(whitespace) == std::string::npos) {
        throw std::invalid_argument("student record requires an ID, title, description and recorder");
    }
    validateDate(row.date, "record date");
    if (!row.offering_id.empty()) {
        requireEnrollment(row.offering_id, row.student_id);
    }
    if ((row.kind == StudentRecordKind::adverse) != row.severity.has_value()) {
        throw std::invalid_argument("only adverse records require a severity");
    }
    if (row.severity) {
        recordSeverityName(*row.severity);
    }
}

Question GradeBook::askQuestion(Question row) {
    if (row.answer) {
        throw std::invalid_argument("new question cannot include an answer");
    }
    validateQuestion(row);
    const auto position = detail::lowerBound(data_.questions, [&](const Question& existing) {
        return existing.id < row.id;
    });
    if (position != data_.questions.end() && position->id == row.id) {
        throw std::invalid_argument("duplicate question ID: " + row.id);
    }
    data_.questions.insert(position, row);
    return row;
}

Question GradeBook::answerQuestion(const std::string& question_id, QuestionAnswer answer) {
    const auto position = findByKey(data_.questions, question_id, by_id);
    if (position == data_.questions.end()) {
        throw std::invalid_argument("unknown question: " + question_id);
    }
    validateAnswer(*position, answer);
    // 首次答复确定归属。后续更正只替换答复字段，保留学生原文。
    if (position->answer && position->answer->teacher_id != answer.teacher_id) {
        throw std::invalid_argument("only the first answering teacher can revise this answer");
    }
    if (position->answer && answer.updated_at < position->answer->updated_at) {
        throw std::invalid_argument("answer update is older than the current answer");
    }
    auto updated = *position;
    updated.answer = answer;
    position->answer = std::move(answer);
    return updated;
}

const Question& GradeBook::questionForStudent(const std::string& question_id,
                                              const std::string& student_id) const {
    const auto& row = requireId(data_.questions, question_id, "question");
    if (row.student_id != student_id) {
        throw std::invalid_argument("only the student who asked can view this question as a student");
    }
    return row;
}

const Question& GradeBook::questionForTeacher(const std::string& question_id,
                                              const std::string& teacher_id) const {
    const auto& row = requireId(data_.questions, question_id, "question");
    requireAssignment(row.offering_id, teacher_id);
    return row;
}

ds::SeqList<Question> GradeBook::questionsForStudent(const std::string& student_id) const {
    student(student_id);
    ds::SeqList<Question> rows;
    for (const auto& row : data_.questions) {
        if (row.student_id == student_id) {
            rows.push_back(row);
        }
    }
    detail::mergeSort(rows, question_order);
    return rows;
}

ds::SeqList<Question> GradeBook::questionsForTeacher(const std::string& offering_id,
                                                     const std::string& teacher_id,
                                                     std::optional<QuestionStatus> status) const {
    requireAssignment(offering_id, teacher_id);
    ds::SeqList<Question> rows;
    for (const auto& row : data_.questions) {
        const auto row_status = row.answer ? QuestionStatus::answered : QuestionStatus::pending;
        if (row.offering_id == offering_id && (!status || status == row_status)) {
            rows.push_back(row);
        }
    }
    detail::mergeSort(rows, question_order);
    ds::Deque<Question> pending;
    for (auto& row : rows) if (!row.urgent || row.answer) pending.push_back(std::move(row));
    for (auto i = rows.size(); i > 0; --i) {
        auto& row = rows[i - 1];
        if (row.urgent && !row.answer) pending.push_front(std::move(row));
    }
    rows.clear();
    while (!pending.empty()) {
        rows.push_back(std::move(pending.front()));
        pending.pop_front();
    }
    return rows;
}

TutoringSession GradeBook::addTutoring(TutoringSession row) {
    validateTutoring(row);
    const auto position = detail::lowerBound(data_.tutoring, [&](const TutoringSession& existing) {
        return existing.overview.id < row.overview.id;
    });
    if (position != data_.tutoring.end() && position->overview.id == row.overview.id) {
        throw std::invalid_argument("duplicate tutoring ID: " + row.overview.id);
    }
    data_.tutoring.insert(position, row);
    return row;
}

TutoringSession GradeBook::editTutoring(const std::string& id, const std::string& teacher_id,
                                        TutoringDetails details, ds::SeqList<std::string> student_ids) {
    const auto position = findByKey(data_.tutoring, id, tutoring_key);
    if (position == data_.tutoring.end()) {
        throw std::invalid_argument("unknown tutoring session: " + id);
    }
    const auto& original = position->overview;
    if (original.teacher_id != teacher_id) {
        throw std::invalid_argument("only the teacher who recorded tutoring can revise it");
    }
    TutoringSession revised{{original.id, original.offering_id, teacher_id, std::move(details)},
                            std::move(student_ids)};
    // 校验完整的新名单后才替换原记录，失败时原辅导信息与名单保持一致。
    validateTutoring(revised);
    auto result = revised;
    *position = std::move(revised);
    return result;
}

ds::SeqList<TutoringOverview> GradeBook::tutoringForStudent(const std::string& student_id) const {
    student(student_id);
    ds::SeqList<TutoringOverview> rows;
    for (const auto& row : data_.tutoring) {
        const auto position = detail::lowerBound(row.student_ids, [&](const std::string& id) {
            return id < student_id;
        });
        if (position != row.student_ids.end() && *position == student_id) {
            rows.push_back(row.overview);
        }
    }
    detail::mergeSort(rows, tutoring_order);
    return rows;
}

ds::SeqList<TutoringSession> GradeBook::tutoringForTeacher(const std::string& offering_id,
                                                         const std::string& teacher_id) const {
    requireAssignment(offering_id, teacher_id);
    ds::SeqList<TutoringSession> rows;
    for (const auto& row : data_.tutoring) {
        if (row.overview.offering_id == offering_id) {
            rows.push_back(row);
        }
    }
    detail::mergeSort(rows, [](const TutoringSession& left, const TutoringSession& right) {
        return tutoring_order(left.overview, right.overview);
    });
    return rows;
}

void GradeBook::validateQuestion(const Question& row) const {
    requireEnrollment(row.offering_id, row.student_id);
    if (row.id.find_first_not_of(whitespace) == std::string::npos ||
        row.title.find_first_not_of(whitespace) == std::string::npos ||
        row.body.find_first_not_of(whitespace) == std::string::npos) {
        throw std::invalid_argument("question requires a nonempty ID, title and body");
    }
    validateTimestamp(row.submitted_at, true, "question time");
    if (row.answer) {
        validateAnswer(row, *row.answer);
    }
}

void GradeBook::validateAnswer(const Question& question, const QuestionAnswer& answer) const {
    requireAssignment(question.offering_id, answer.teacher_id);
    if (answer.body.find_first_not_of(whitespace) == std::string::npos) {
        throw std::invalid_argument("answer must be nonempty");
    }
    validateTimestamp(answer.updated_at, true, "answer time");
    if (answer.updated_at < question.submitted_at) {
        throw std::invalid_argument("answer time is earlier than the question");
    }
}

void GradeBook::validateTutoring(TutoringSession& row) const {
    const auto& overview = row.overview;
    requireAssignment(overview.offering_id, overview.teacher_id);
    if (overview.id.find_first_not_of(whitespace) == std::string::npos ||
        overview.details.topic.find_first_not_of(whitespace) == std::string::npos ||
        overview.details.summary.find_first_not_of(whitespace) == std::string::npos ||
        row.student_ids.empty()) {
        throw std::invalid_argument("tutoring requires an ID, topic, summary and at least one student");
    }
    validateDate(overview.details.date, "tutoring date");
    sortUnique(row.student_ids, [](const std::string& id) -> const std::string& { return id; },
               "tutoring participant");
    for (const auto& student_id : row.student_ids) {
        requireEnrollment(overview.offering_id, student_id);
    }
}

int parseTeacherEvaluationScore(std::string_view value) {
    if (!value.empty() && value.size() <= 3) {
        int score = 0;
        for (const char digit : value) {
            if (digit < '0' || digit > '9') {
                throw std::invalid_argument("evaluation score must be an integer from 1 to 100");
            }
            score = score * 10 + digit - '0';
        }
        if (score >= 1 && score <= 100) {
            return score;
        }
    }
    throw std::invalid_argument("evaluation score must be an integer from 1 to 100");
}

TeacherEvaluation GradeBook::recordTeacherEvaluation(TeacherEvaluation row) {
    validateTeacherEvaluation(row);
    auto& evaluations = data_.teacher_evaluations;
    const auto key = evaluation_key(row);
    const auto position = detail::lowerBound(evaluations, [&](const TeacherEvaluation& current) {
        return evaluation_key(current) < key;
    });
    auto saved = row;
    // 复合键相同则直接更新原评价，统计仍按一条计算。
    if (position != evaluations.end() && evaluation_key(*position) == key) {
        if (row.updated_at < position->updated_at) {
            throw std::invalid_argument("evaluation update is older than the current evaluation");
        }
        *position = std::move(row);
    } else {
        evaluations.insert(position, std::move(row));
    }
    return saved;
}

ds::SeqList<TeacherEvaluation> GradeBook::evaluationsForStudent(const std::string& student_id) const {
    student(student_id);
    ds::SeqList<TeacherEvaluation> rows;
    for (const auto& row : data_.teacher_evaluations) {
        if (row.student_id == student_id) {
            rows.push_back(row);
        }
    }
    return rows;
}

TeacherEvaluationSummary GradeBook::teacherEvaluationSummary(
    const std::string& teacher_id, const EvaluationScope& scope) const {
    teacher(teacher_id);
    const auto rows = buildEvaluationRows(evaluationOfferings(scope));
    const auto position = findByKey(rows, teacher_id, [](const TeacherEvaluationRankRow& row) -> const std::string& {
        return row.summary.teacher.id;
    });
    if (position == rows.end()) {
        throw std::invalid_argument("teacher " + teacher_id + " is not assigned in this scope");
    }
    return position->summary;
}

ds::SeqList<TeacherEvaluation> GradeBook::evaluationDetails(
    const std::string& staff_id, const EvaluationScope& scope) const {
    requireProfileStaff(staff_id, "teacher evaluations");
    ds::SeqList<TeacherEvaluation> rows;
    for (const auto* row : evaluationsInOfferings(evaluationOfferings(scope))) {
        rows.push_back(*row);
    }
    return rows;
}

ds::SeqList<TeacherEvaluationRankRow> GradeBook::evaluationRanking(
    const std::string& staff_id, const EvaluationScope& scope) const {
    requireProfileStaff(staff_id, "teacher evaluations");
    auto rows = buildEvaluationRows(evaluationOfferings(scope));
    rankByRoundedPoints(rows, [](const TeacherEvaluationRankRow& row) {
        return row.summary.average_hundredths;
    });
    return rows;
}

ds::SeqList<Offering> GradeBook::evaluationOfferings(const EvaluationScope& scope) const {
    switch (scope.kind) {
        case EvaluationScopeKind::offering:
            return {offering(scope.id)};
        case EvaluationScopeKind::course:
            return offeringsForCourse(scope.id);
    }
    throw std::invalid_argument("invalid teacher evaluation scope");
}

ds::SeqList<const TeacherEvaluation*> GradeBook::evaluationsInOfferings(
    const ds::SeqList<Offering>& offerings) const {
    ds::SeqList<const TeacherEvaluation*> rows;
    for (const auto& offering : offerings) {
        auto position = detail::lowerBound(data_.teacher_evaluations, [&](const TeacherEvaluation& row) {
            return row.offering_id < offering.id;
        });
        for (; position != data_.teacher_evaluations.end() && position->offering_id == offering.id;
             ++position) {
            rows.push_back(&*position);
        }
    }
    return rows;
}

ds::SeqList<TeacherEvaluationRankRow> GradeBook::buildEvaluationRows(
    const ds::SeqList<Offering>& offerings) const {
    struct Totals {
        std::int64_t points = 0;
        std::int64_t count = 0;
    };
    ds::AvlMap<std::string, Totals> totals;
    for (const auto& offering : offerings) {
        for (const auto& teacher : teachersForOffering(offering.id)) {
            totals.try_emplace(teacher.id);
        }
    }
    // 汇总明细的整数分数再取平均，跨班时每条评价等权。
    for (const auto* row : evaluationsInOfferings(offerings)) {
        auto& total = totals.at(row->teacher_id);
        total.points += row->score * 100;
        ++total.count;
    }

    ds::SeqList<TeacherEvaluationRankRow> rows;
    for (const auto& [teacher_id, total] : totals) {
        const auto average = total.count > 0
            ? std::optional<int>(roundedAverage(total.points, total.count)) : std::nullopt;
        rows.push_back({{teacher(teacher_id), static_cast<std::size_t>(total.count), average}, std::nullopt});
    }
    return rows;
}

ds::SeqList<Offering> GradeBook::offeringsInCourseOrder(const std::optional<std::string>& course_id) const {
    auto rows = course_id ? offeringsForCourse(*course_id) : data_.offerings;
    detail::mergeSort(rows, [](const Offering& left, const Offering& right) {
        return std::tie(left.course_id, left.id) < std::tie(right.course_id, right.id);
    });
    return rows;
}

ds::SeqList<CoursePersonRow> GradeBook::teachersByCourse(const std::optional<std::string>& course_id) const {
    ds::SeqList<CoursePersonRow> rows;
    for (const auto& offering : offeringsInCourseOrder(course_id)) {
        for (auto& teacher : teachersForOffering(offering.id)) {
            rows.push_back({offering, std::move(teacher)});
        }
    }
    return rows;
}

ds::SeqList<CoursePersonRow> GradeBook::studentsByCourse(const std::optional<std::string>& course_id) const {
    ds::SeqList<CoursePersonRow> rows;
    for (const auto& offering : offeringsInCourseOrder(course_id)) {
        for (auto& student : rankingStudents(offering.id)) {
            rows.push_back({offering, std::move(student)});
        }
    }
    return rows;
}

void GradeBook::validateTeacherEvaluation(const TeacherEvaluation& row) const {
    requireEnrollment(row.offering_id, row.student_id);
    requireAssignment(row.offering_id, row.teacher_id);
    if (row.score < 1 || row.score > 100) {
        throw std::invalid_argument("evaluation score must be an integer from 1 to 100");
    }
    validateTimestamp(row.updated_at, true, "evaluation time");
}

ds::SeqList<NotificationDelivery> GradeBook::buildNotificationDeliveries(const NotificationTarget& target) const {
    notificationAudienceName(target.audience);
    const auto offering_id = target.offering_id.empty() ? std::nullopt
                                                       : std::optional<std::string>(target.offering_id);
    if (offering_id) {
        offering(*offering_id);
    }
    ds::SeqList<NotificationDelivery> deliveries;
    const auto appendRecipients = [&](RecipientRole role, const ds::SeqList<Person>& people) {
        for (const auto& person : people) {
            NotificationRecipient recipient{role, person.id};
            const auto contact = findByKey(data_.notification_contacts, recipient_key(recipient), contact_key);
            deliveries.push_back({std::move(recipient),
                                  contact == data_.notification_contacts.end() ? "" : contact->email, ""});
        }
    };
    if (includesRole(target.audience, RecipientRole::teacher)) {
        appendRecipients(RecipientRole::teacher, offering_id ? teachersForOffering(*offering_id) : data_.teachers);
    }
    if (includesRole(target.audience, RecipientRole::student)) {
        appendRecipients(RecipientRole::student, rankingStudents(offering_id));
    }
    return deliveries;
}

NotificationPreview GradeBook::previewNotification(const std::string& staff_id,
                                                     const NotificationTarget& target) const {
    requireProfileStaff(staff_id, "notifications");
    NotificationPreview preview;
    for (const auto& row : buildNotificationDeliveries(target)) {
        if (row.recipient.role == RecipientRole::teacher) {
            ++preview.teachers;
        } else {
            ++preview.students;
        }
        if (row.email.empty()) {
            ++preview.missing_email;
        }
    }
    return preview;
}

Notification GradeBook::publishNotification(NotificationMessage message) {
    requireProfileStaff(message.publisher_id, "notifications");
    validateNotificationMessage(message);
    const auto position = detail::lowerBound(data_.notifications, [&](const Notification& row) {
        return row.message.id < message.id;
    });
    if (position != data_.notifications.end() && position->message.id == message.id) {
        throw std::invalid_argument("duplicate notification ID: " + message.id);
    }
    auto deliveries = buildNotificationDeliveries(message.target);
    if (deliveries.empty()) {
        throw std::invalid_argument("notification has no recipients");
    }
    // 这里固定名单和邮箱，后续查收不再重新计算目标范围。
    auto saved = queuedNotification(std::move(message), std::move(deliveries));
    data_.notifications.insert(position, saved);
    return saved;
}

const Notification& GradeBook::notificationForStaff(const std::string& staff_id, const std::string& id) const {
    requireProfileStaff(staff_id, "notifications");
    return requireId(data_.notifications, id, "notification", notification_key);
}

ds::SeqList<NotificationMessage> GradeBook::notificationsPublishedBy(const std::string& staff_id) const {
    requireProfileStaff(staff_id, "notifications");
    ds::SeqList<NotificationMessage> messages;
    for (const auto& notice : data_.notifications) {
        if (notice.message.publisher_id == staff_id) {
            messages.push_back(notice.message);
        }
    }
    detail::mergeSort(messages, [](const NotificationMessage& left, const NotificationMessage& right) {
        if (left.published_at != right.published_at) {
            return left.published_at > right.published_at;
        }
        return left.id < right.id;
    });
    return messages;
}

ds::SeqList<NotificationInboxRow> GradeBook::notificationInbox(
    const NotificationRecipient& recipient, std::optional<bool> read) const {
    requireNotificationRecipient(recipient);
    ds::SeqList<NotificationInboxRow> rows;
    for (const auto& row : data_.notifications) {
        const auto delivery = findByKey(row.deliveries, recipient_key(recipient), delivery_key);
        if (delivery != row.deliveries.end() && (!read || *read == !delivery->read_at.empty())) {
            const auto& message = row.message;
            rows.push_back({message.id, message.publishing_unit, message.title, message.published_at,
                            delivery->read_at});
        }
    }
    detail::mergeSort(rows, [](const NotificationInboxRow& left, const NotificationInboxRow& right) {
        if (left.published_at != right.published_at) {
            return left.published_at > right.published_at;
        }
        return left.id < right.id;
    });
    return rows;
}

NotificationReceipt GradeBook::notificationMailPreview(
    const std::string& id, const NotificationRecipient& recipient) const {
    requireNotificationRecipient(recipient);
    const auto& row = requireId(data_.notifications, id, "notification", notification_key);
    return {row.message, row.deliveries[notificationDeliveryIndex(row, recipient)]};
}

NotificationRead GradeBook::openNotification(const std::string& id, const NotificationRecipient& recipient,
                                              std::string read_at) {
    requireNotificationRecipient(recipient);
    const auto position = findByKey(data_.notifications, id, notification_key);
    if (position == data_.notifications.end()) {
        throw std::invalid_argument("unknown notification: " + id);
    }
    auto& delivery = position->deliveries[notificationDeliveryIndex(*position, recipient)];
    NotificationRead result{{position->message, delivery}, delivery.read_at.empty()};
    if (result.newly_read) {
        validateTimestamp(read_at, true, "notification read time");
        if (read_at < position->message.published_at) {
            throw std::invalid_argument("notification read time is earlier than its publication");
        }
        result.receipt.delivery.read_at = read_at;
        delivery.read_at = std::move(read_at);
    }
    return result;
}

std::size_t GradeBook::notificationDeliveryIndex(
    const Notification& row, const NotificationRecipient& recipient) const {
    const auto position = findByKey(row.deliveries, recipient_key(recipient), delivery_key);
    if (position == row.deliveries.end()) {
        throw std::invalid_argument("recipient is not authorized for this notification");
    }
    return static_cast<std::size_t>(position - row.deliveries.begin());
}

void GradeBook::requireNotificationRecipient(const NotificationRecipient& recipient) const {
    switch (recipient.role) {
        case RecipientRole::teacher:
            teacher(recipient.id);
            return;
        case RecipientRole::student:
            student(recipient.id);
            return;
    }
    throw std::invalid_argument("invalid notification recipient role");
}

void GradeBook::validateNotificationMessage(const NotificationMessage& message) const {
    if (message.id.find_first_not_of(whitespace) == std::string::npos ||
        message.publisher_id.find_first_not_of(whitespace) == std::string::npos ||
        message.publishing_unit.find_first_not_of(whitespace) == std::string::npos ||
        message.title.find_first_not_of(whitespace) == std::string::npos ||
        message.body.find_first_not_of(whitespace) == std::string::npos) {
        throw std::invalid_argument("notification requires an ID, publisher, unit, title and body");
    }
    notificationAudienceName(message.target.audience);
    validateTimestamp(message.published_at, true, "notification publication time");
}

void GradeBook::validateStoredNotification(Notification& row) const {
    validateNotificationMessage(row.message);
    if (row.deliveries.empty()) {
        throw std::invalid_argument("notification has no recipients");
    }
    sortUnique(row.deliveries, delivery_key, "notification recipient");
    for (const auto& delivery : row.deliveries) {
        recipientRoleName(delivery.recipient.role);
        if (delivery.recipient.id.find_first_not_of(whitespace) == std::string::npos ||
            !includesRole(row.message.target.audience, delivery.recipient.role)) {
            throw std::invalid_argument("invalid recipient for notification: " + row.message.id);
        }
        validateNotificationEmail(delivery.email);
        if (!delivery.read_at.empty()) {
            validateTimestamp(delivery.read_at, true, "notification read time");
            if (delivery.read_at < row.message.published_at) {
                throw std::invalid_argument("notification read time is earlier than its publication");
            }
        }
    }
}

void GradeBook::validateLesson(const Lesson& row) const {
    if (row.id.find_first_not_of(" \t\r\n") == std::string::npos ||
        row.topic.find_first_not_of(" \t\r\n") == std::string::npos) {
        throw std::invalid_argument("lesson requires a nonempty ID and topic");
    }
    validateDate(row.date);
    requireAssignment(row.offering_id, row.teacher_id);
}

void GradeBook::validateAttendance(const Attendance& row) const {
    const auto& offering_id = lesson(row.lesson_id).offering_id;
    requireEnrollment(offering_id, row.student_id);
    requireAssignment(offering_id, row.recorded_by);
    attendanceStatusName(row.status);
}

void GradeBook::requireEnrollment(const std::string& offering_id, const std::string& student_id) const {
    if (findByKey(data_.enrollments, std::tie(offering_id, student_id), student_key) ==
        data_.enrollments.end()) {
        throw std::invalid_argument("student " + student_id + " is not enrolled in " + offering_id);
    }
}

void GradeBook::validateFormulaRecord(const GradeFormula& formula) const {
    offering(formula.offering_id);
    requireAssignment(formula.offering_id, formula.updated_by);
    validateTimestamp(formula.updated_at, true, "formula update time");
}

void GradeBook::requireAssignment(const std::string& offering_id, const std::string& teacher_id) const {
    if (findByKey(data_.assignments, std::tie(offering_id, teacher_id), assignment_key) ==
        data_.assignments.end()) {
        throw std::invalid_argument("teacher " + teacher_id + " is not assigned to " + offering_id);
    }
}

}  // namespace teaching
