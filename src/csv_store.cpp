#include "teaching/csv_store.hpp"

#include <charconv>

#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <tuple>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace teaching {
namespace {

using Path = std::filesystem::path;
using Row = ds::SeqList<std::string>;
const Row grade_header{"offering_id", "student_id", "regular", "total", "recorded_by"};
const Row lesson_header{"lesson_id", "offering_id", "teacher_id", "date", "topic"};
const Row attendance_header{"lesson_id", "student_id", "status", "recorded_by"};
const Row homework_header{"homework_id", "offering_id", "teacher_id", "title", "description", "due_at"};
const Row submission_header{"homework_id", "student_id", "kind", "content", "submitted_at",
                            "score", "feedback", "reviewed_by"};
const Row student_record_header{"record_id", "student_id", "kind", "date", "title", "description",
                                "offering_id", "severity", "recorded_by"};
const Row legacy_question_header{"question_id", "offering_id", "student_id", "title", "body", "submitted_at",
                          "answer_teacher_id", "answer_body", "answer_updated_at"};
const Row question_header{"question_id", "offering_id", "student_id", "title", "body", "submitted_at",
                         "answer_teacher_id", "answer_body", "answer_updated_at", "urgent"};
const Row prerequisite_header{"prereq_course_id", "course_id", "duration_terms"};
const Row formula_header{"offering_id", "expression", "updated_by", "updated_at"};
const Row outline_header{"course_id", "node_id", "parent_id", "title", "hours"};
const Row tutoring_header{"tutoring_id", "offering_id", "teacher_id", "date", "topic", "summary", "student_id"};
const Row legacy_evaluation_header{"offering_id", "teacher_id", "student_id", "score", "comment", "updated_at"};
const Row evaluation_header{"offering_id", "teacher_id", "student_id", "score", "comment", "updated_at", "score_scale"};
const Row notification_header{"notification_id", "publisher_id", "publishing_unit", "title", "body",
                              "published_at", "offering_id", "audience", "recipient_role", "recipient_id",
                              "email", "read_at"};
const Row review_header{"submissions_csv", "grades_csv"};
constexpr auto review_journal = ".homework-review.csv";

void failIo(const Path& path) {
    throw std::system_error(errno, std::generic_category(), path.string());
}

// 独立的锁文件供录入进程共用，关闭文件描述符时释放锁。
class FileLock {
public:
    explicit FileLock(const Path& path, bool existing_only = false)
        : descriptor_(::open(path.c_str(), existing_only ? O_RDONLY : O_CREAT | O_RDWR, 0600)) {
        if (descriptor_ == -1) {
            if (existing_only && errno == ENOENT) {
                return;
            }
            failIo(path);
        }
        while (::flock(descriptor_, LOCK_EX) == -1) {
            if (errno == EINTR) {
                continue;
            }
            const auto error = errno;
            ::close(descriptor_);
            throw std::system_error(error, std::generic_category(), path.string());
        }
    }

    ~FileLock() {
        if (descriptor_ != -1) {
            ::close(descriptor_);
        }
    }
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    explicit operator bool() const { return descriptor_ != -1; }

private:
    int descriptor_;
};

// 临时文件建在目标文件旁边，便于写完后原子替换。异常时析构负责清理。
class TemporaryFile {
public:
    explicit TemporaryFile(const Path& target)
        : name_(target.string() + ".tmp.XXXXXX"), descriptor_(::mkstemp(name_.data())) {
        if (descriptor_ == -1) {
            failIo(target);
        }
    }

    ~TemporaryFile() {
        if (descriptor_ != -1) {
            ::close(descriptor_);
        }
        if (!name_.empty()) {
            ::unlink(name_.c_str());
        }
    }

    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    void replace(const Path& target, std::string_view content) {
        // write 可能只写入一部分，逐步缩短视图直到内容全部写完。
        while (!content.empty()) {
            const auto written = ::write(descriptor_, content.data(), content.size());
            if (written > 0) {
                content.remove_prefix(static_cast<std::size_t>(written));
            } else if (written == 0) {
                throw std::runtime_error("could not write " + name_);
            } else if (errno != EINTR) {
                failIo(name_);
            }
        }
        // 先同步并关闭临时文件，确认无误后才替换原 CSV。
        while (::fsync(descriptor_) == -1) {
            if (errno != EINTR) {
                failIo(name_);
            }
        }
        if (::close(std::exchange(descriptor_, -1)) == -1) {
            failIo(name_);
        }
        std::filesystem::rename(name_, target);
        name_.clear();
    }

private:
    std::string name_;
    int descriptor_;
};

ds::SeqList<Row> parseCsv(std::istream& stream, const Path& path) {
    const std::string contents{std::istreambuf_iterator<char>(stream), {}};
    std::string_view input(contents);
    // 跳过可选的 UTF-8 BOM，避免它成为表头的一部分。
    if (input.substr(0, 3) == "\xEF\xBB\xBF") {
        input.remove_prefix(3);
    }

    // 按字段状态读取。引号内的逗号和换行是字段内容。
    enum class Field { start, bare, quoted, closed };
    Field state = Field::start;
    Row row;
    std::string field;
    ds::SeqList<Row> rows;
    const auto finishField = [&] {
        row.push_back(std::move(field));
        field.clear();
        state = Field::start;
    };
    const auto finishRow = [&] {
        finishField();
        rows.push_back(std::move(row));
        row.clear();
    };
    const auto malformed = [&] {
        return std::runtime_error(path.string() + ": invalid quoting in CSV record " +
                                  std::to_string(rows.size() + 1));
    };

    for (std::size_t index = 0; index < input.size(); ++index) {
        const char character = input[index];
        if (state == Field::quoted) {
            if (character == '"') {
                state = Field::closed;
            } else {
                field += character;
            }
        } else if (character == '"' && state == Field::closed) {
            // 引号字段中的两个连续双引号表示一个字面双引号。
            field += '"';
            state = Field::quoted;
        } else if (character == ',') {
            finishField();
        } else if (character == '\n' || character == '\r') {
            if (character == '\r' && index + 1 < input.size() && input[index + 1] == '\n') {
                ++index;
            }
            finishRow();
        } else if (character == '"' && state == Field::start) {
            state = Field::quoted;
        } else if (character == '"' || state == Field::closed) {
            throw malformed();
        } else {
            field += character;
            state = Field::bare;
        }
    }
    if (state == Field::quoted) {
        throw malformed();
    }
    // 文件末尾可以省略换行，此时提交最后一条记录。
    if (state != Field::start || !row.empty()) {
        finishRow();
    }
    return rows;
}

template <class T, class Decode>
ds::SeqList<T> decodeRows(std::istream& input, const Path& path, const Row& header, Decode decode,
                          const Row& legacy_header = {}) {
    const auto rows = parseCsv(input, path);
    if (rows.empty() || (rows.front() != header && rows.front() != legacy_header)) {
        throw std::runtime_error(path.string() + ": unexpected CSV header");
    }
    ds::SeqList<T> result;
    for (std::size_t index = 1; index < rows.size(); ++index) {
        try {
            if (rows[index].size() != rows.front().size()) {
                throw std::invalid_argument("incorrect number of fields");
            }
            result.push_back(decode(rows[index]));
        } catch (const std::invalid_argument& error) {
            throw std::runtime_error(path.string() + ": CSV record " +
                                     std::to_string(index + 1) + ": " + error.what());
        }
    }
    return result;
}

template <class T, class Decode>
ds::SeqList<T> readRows(const Path& path, const Row& header, Decode decode, bool optional = false,
                        const Row& legacy_header = {}) {
    if (optional && !std::filesystem::exists(path)) {
        return {};
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("could not open " + path.string());
    }
    return decodeRows<T>(input, path, header, decode, legacy_header);
}

std::optional<Score> readScore(const std::string& value) {
    return value.empty() ? std::nullopt : std::optional<Score>(Score::parse(value));
}

std::optional<int> readCredits(std::string_view value) {
    if (value.empty()) {
        return std::nullopt;
    }
    const auto invalid = [] {
        return std::invalid_argument("course credits must be positive with at most two decimal places");
    };
    const auto parseDigits = [&](std::string_view part) {
        int result = 0;
        if (part.empty() || part.find_first_not_of("0123456789") != std::string_view::npos ||
            std::from_chars(part.data(), part.data() + part.size(), result).ec != std::errc{}) {
            throw invalid();
        }
        return result;
    };
    const auto dot = value.find('.');
    const int whole = parseDigits(value.substr(0, dot));
    std::int64_t hundredths = static_cast<std::int64_t>(whole) * 100;
    if (dot != std::string_view::npos) {
        const auto fractional = value.substr(dot + 1);
        if (fractional.size() > 2) {
            throw invalid();
        }
        hundredths += parseDigits(fractional) * (fractional.size() == 1 ? 10 : 1);
    }
    if (hundredths <= 0 || hundredths > std::numeric_limits<int>::max()) {
        throw invalid();
    }
    return static_cast<int>(hundredths);
}

void appendRow(std::string& output, const Row& row) {
    bool first = true;
    for (const auto& value : row) {
        if (!first) {
            output += ',';
        }
        first = false;
        if (value.find_first_of(",\"\r\n") == std::string::npos) {
            output += value;
            continue;
        }
        // 含分隔符、换行或引号的字段需要加引号，字段内的引号写成两个。
        output += '"';
        for (const char character : value) {
            if (character == '"') {
                output += '"';
            }
            output += character;
        }
        output += '"';
    }
    output += '\n';
}

template <class T, class Encode>
std::string encodeRows(const Row& header, const ds::SeqList<T>& rows, Encode encode) {
    std::string content;
    appendRow(content, header);
    for (const auto& row : rows) {
        appendRow(content, encode(row));
    }
    return content;
}

template <class T, class Encode>
void writeRows(const Path& path, const Row& header, const ds::SeqList<T>& rows, Encode encode) {
    TemporaryFile(path).replace(path, encodeRows(header, rows, encode));
}

Row encodeGrade(const Grade& row) {
    return {row.offering_id, row.student_id, row.regular ? row.regular->format() : "",
            row.total ? row.total->format() : "", row.recorded_by};
}

Row encodeSubmission(const HomeworkSubmission& row) {
    return {row.homework_id, row.student_id, row.kind, row.content, row.submitted_at,
            row.score ? row.score->format() : "", row.feedback, row.reviewed_by};
}

Grade decodeGrade(const Row& row) {
    return {row[0], row[1], readScore(row[2]), readScore(row[3]), row[4]};
}

HomeworkSubmission decodeSubmission(const Row& row) {
    return {row[0], row[1], row[2], row[3], row[4], readScore(row[5]), row[6], row[7]};
}

StudentRecord decodeStudentRecord(const Row& row) {
    const auto severity = row[7].empty() ? std::nullopt
                                         : std::optional<RecordSeverity>(parseRecordSeverity(row[7]));
    return {row[0], row[1], parseStudentRecordKind(row[2]), row[3], row[4], row[5], row[6],
            severity, row[8]};
}

Question decodeQuestion(const Row& row) {
    std::optional<QuestionAnswer> answer;
    if (!row[6].empty() || !row[7].empty() || !row[8].empty()) {
        answer = QuestionAnswer{row[6], row[7], row[8]};
    }
    const bool extended = row.size() == question_header.size();
    if (extended && row[9] != "0" && row[9] != "1") throw std::invalid_argument("urgent must be 0 or 1");
    return {row[0], row[1], row[2], row[3], row[4], row[5], std::move(answer), extended && row[9] == "1"};
}

Row encodeQuestion(const Question& row) {
    return {row.id, row.offering_id, row.student_id, row.title, row.body, row.submitted_at,
            row.answer ? row.answer->teacher_id : "", row.answer ? row.answer->body : "",
            row.answer ? row.answer->updated_at : "", row.urgent ? "1" : "0"};
}

ds::SeqList<TutoringSession> readTutoring(const Path& path) {
    auto participants = readRows<TutoringSession>(path, tutoring_header, [](const Row& row) {
        return TutoringSession{{row[0], row[1], row[2], {row[3], row[4], row[5]}}, {row[6]}};
    }, true);
    const auto metadata = [](const TutoringOverview& row) {
        return std::tie(row.offering_id, row.teacher_id, row.details.date, row.details.topic, row.details.summary);
    };
    ds::AvlMap<std::string, std::size_t> positions;
    ds::SeqList<TutoringSession> sessions;
    for (auto& row : participants) {
        const auto [position, inserted] = positions.try_emplace(row.overview.id, sessions.size());
        if (inserted) {
            sessions.push_back(std::move(row));
        } else {
            auto& session = sessions[position->second];
            if (metadata(session.overview) != metadata(row.overview)) {
                throw std::invalid_argument(path.string() + ": inconsistent tutoring metadata: " + row.overview.id);
            }
            session.student_ids.push_back(std::move(row.student_ids.front()));
        }
    }
    return sessions;
}

void writeTutoring(const Path& path, const ds::SeqList<TutoringSession>& sessions) {
    // 同一次辅导按参与人展开为多行，原子替换整个文件可一次保存完整名单。
    std::string content;
    appendRow(content, tutoring_header);
    for (const auto& session : sessions) {
        const auto& row = session.overview;
        for (const auto& student_id : session.student_ids) {
            appendRow(content, {row.id, row.offering_id, row.teacher_id, row.details.date,
                                row.details.topic, row.details.summary, student_id});
        }
    }
    TemporaryFile(path).replace(path, content);
}

ds::SeqList<Notification> readNotifications(const Path& path) {
    auto deliveries = readRows<Notification>(path, notification_header, [](const Row& row) {
        return Notification{{row[0], row[1], row[2], row[3], row[4], row[5],
                             {row[6], parseNotificationAudience(row[7])}},
                            {{{parseRecipientRole(row[8]), row[9]}, row[10], row[11]}}};
    }, true);
    const auto metadata = [](const NotificationMessage& row) {
        return std::tie(row.publisher_id, row.publishing_unit, row.title, row.body, row.published_at,
                        row.target.offering_id, row.target.audience);
    };
    ds::AvlMap<std::string, std::size_t> positions;
    ds::SeqList<Notification> notices;
    for (auto& row : deliveries) {
        const auto [position, inserted] = positions.try_emplace(row.message.id, notices.size());
        if (inserted) {
            notices.push_back(std::move(row));
        } else {
            auto& notice = notices[position->second];
            if (metadata(notice.message) != metadata(row.message)) {
                throw std::invalid_argument(path.string() + ": inconsistent notification metadata: " +
                                            row.message.id);
            }
            notice.deliveries.push_back(std::move(row.deliveries.front()));
        }
    }
    return notices;
}

void writeNotifications(const Path& path, const ds::SeqList<Notification>& notices) {
    // 通知正文、收件名单和已读记录共用一个文件，发布时原子保存整个快照。
    std::string content;
    appendRow(content, notification_header);
    for (const auto& notice : notices) {
        const auto& message = notice.message;
        for (const auto& delivery : notice.deliveries) {
            appendRow(content, {message.id, message.publisher_id, message.publishing_unit, message.title,
                                message.body, message.published_at, message.target.offering_id,
                                std::string(notificationAudienceName(message.target.audience)),
                                std::string(recipientRoleName(delivery.recipient.role)), delivery.recipient.id,
                                delivery.email, delivery.read_at});
        }
    }
    TemporaryFile(path).replace(path, content);
}

struct PendingReview {
    std::string submissions;
    std::string grades;
};

void applyReview(const Path& directory, const PendingReview& review) {
    // 日志保留到两个文件都替换成功，重放同一份内容不会产生重复记录。
    TemporaryFile(directory / "homework_submissions.csv")
        .replace(directory / "homework_submissions.csv", review.submissions);
    TemporaryFile(directory / "grades.csv").replace(directory / "grades.csv", review.grades);
    std::filesystem::remove(directory / review_journal);
}

GradeBook readBook(const Path& directory, const PendingReview* pending = nullptr) {
    const auto person = [](const Row& row) { return Person{row[0], row[1]}; };
    Dataset data;
    data.teachers = readRows<Person>(directory / "teachers.csv", {"teacher_id", "name"}, person);
    data.students = readRows<Person>(directory / "students.csv", {"student_id", "name"}, person);
    // 兼容旧的双列表头。缺少学分不影响其他教学功能的加载。
    data.courses = readRows<Course>(directory / "courses.csv", {"course_id", "name", "credits"},
        [](const Row& row) {
            return Course{row[0], row[1], row.size() == 3 ? readCredits(row[2]) : std::nullopt};
        }, false, {"course_id", "name"});
    data.offerings = readRows<Offering>(
        directory / "offerings.csv", {"offering_id", "course_id", "term", "section"}, [](const Row& row) {
            return Offering{row[0], row[1], row[2], row[3]};
        });
    data.assignments = readRows<Assignment>(
        directory / "assignments.csv", {"offering_id", "teacher_id"}, [](const Row& row) {
            return Assignment{row[0], row[1]};
        });
    data.enrollments = readRows<Enrollment>(
        directory / "enrollments.csv", {"offering_id", "student_id"}, [](const Row& row) {
            return Enrollment{row[0], row[1]};
        });
    data.attendance = readRows<Attendance>(directory / "attendance.csv", attendance_header,
        [](const Row& row) {
            return Attendance{row[0], row[1], parseAttendanceStatus(row[2]), row[3]};
        }, true);
    data.lessons = readRows<Lesson>(directory / "lessons.csv", lesson_header,
        [](const Row& row) {
            return Lesson{row[0], row[1], row[2], row[3], row[4]};
        }, true);
    data.homeworks = readRows<Homework>(directory / "homeworks.csv", homework_header,
        [](const Row& row) {
            return Homework{row[0], row[1], row[2], row[3], row[4], row[5]};
        }, true);
    data.profile_staff = readRows<Person>(directory / "profile_staff.csv", {"staff_id", "name"}, person, true);
    data.student_records = readRows<StudentRecord>(directory / "student_records.csv", student_record_header,
                                                   decodeStudentRecord, true);
    data.questions = readRows<Question>(directory / "questions.csv", question_header, decodeQuestion, true, legacy_question_header);
    data.prerequisites = readRows<CoursePrerequisite>(directory / "prerequisites.csv", prerequisite_header, [](const Row& row) {
        std::int64_t terms = 1;
        if (!row[2].empty()) {
            const auto* end = row[2].data() + row[2].size();
            const auto parsed = std::from_chars(row[2].data(), end, terms);
            if (parsed.ec != std::errc{} || parsed.ptr != end || terms <= 0) {
                throw std::invalid_argument("duration_terms must be a positive integer");
            }
        }
        return CoursePrerequisite{row[0], row[1], terms};
    }, true);
    data.grade_formulas = readRows<GradeFormula>(directory / "grade_formulas.csv", formula_header, [](const Row& row) {
        return GradeFormula{row[0], row[1], row[2], row[3]};
    }, true);
    data.course_outline = readRows<CourseOutlineNode>(directory / "course_outline.csv", outline_header, [](const Row& row) {
        std::size_t end = 0;
        double hours;
        try { hours = std::stod(row[4], &end); }
        catch (const std::out_of_range&) { throw std::invalid_argument("outline hours are out of range"); }
        if (end != row[4].size()) throw std::invalid_argument("outline hours must be numeric");
        return CourseOutlineNode{row[0], row[1], row[2], row[3], hours};
    }, true);
    data.tutoring = readTutoring(directory / "tutoring.csv");
    data.teacher_evaluations = readRows<TeacherEvaluation>(
        directory / "teacher_evaluations.csv", evaluation_header, [](const Row& row) {
            const int score = parseTeacherEvaluationScore(row[3]);
            const bool legacy = row.size() == legacy_evaluation_header.size();
            if ((legacy && score > 5) || (!legacy && row[6] != "100")) {
                throw std::invalid_argument("invalid teacher evaluation score or scale");
            }
            // 旧表分值按原满分换算，写入后全表会带百分制标记。
            return TeacherEvaluation{row[0], row[1], row[2], legacy ? score * 20 : score, row[4], row[5]};
        }, true, legacy_evaluation_header);
    data.notification_contacts = readRows<NotificationContact>(
        directory / "notification_contacts.csv", {"role", "person_id", "email"}, [](const Row& row) {
            return NotificationContact{{parseRecipientRole(row[0]), row[1]}, row[2]};
        }, true);
    data.notifications = readNotifications(directory / "notifications.csv");
    const auto grades_path = directory / "grades.csv";
    const auto submissions_path = directory / "homework_submissions.csv";
    if (pending) {
        std::istringstream grades(pending->grades);
        std::istringstream submissions(pending->submissions);
        data.grades = decodeRows<Grade>(grades, grades_path, grade_header, decodeGrade);
        data.submissions = decodeRows<HomeworkSubmission>(
            submissions, submissions_path, submission_header, decodeSubmission);
    } else {
        data.grades = readRows<Grade>(grades_path, grade_header, decodeGrade);
        data.submissions = readRows<HomeworkSubmission>(
            submissions_path, submission_header, decodeSubmission, true);
    }
    return GradeBook(std::move(data));
}

// 调用者持有文件锁，查询和写入都先完成上一次可能中断的批改。
GradeBook readLockedBook(const Path& directory) {
    const auto path = directory / review_journal;
    if (!std::filesystem::exists(path)) {
        return readBook(directory);
    }
    const auto reviews = readRows<PendingReview>(path, review_header, [](const Row& row) {
        return PendingReview{row[0], row[1]};
    });
    if (reviews.size() != 1) {
        throw std::runtime_error(path.string() + ": invalid pending homework review");
    }
    // 先把日志中的两张表一起加载校验，通过后才替换磁盘上的文件。
    auto book = readBook(directory, &reviews.front());
    applyReview(directory, reviews.front());
    return book;
}

}  // namespace

GradeBook CsvStore::load() const {
    const auto lock_path = directory_ / ".grades.lock";
    if (const FileLock lock(lock_path, true); lock) {
        return readLockedBook(directory_);
    }

    // 从未写入的目录可以直接读。读完再检查一次锁，覆盖首次写入并发发生的情况。
    std::optional<GradeBook> book;
    std::exception_ptr failure;
    try {
        book.emplace(readBook(directory_));
    } catch (...) {
        failure = std::current_exception();
    }
    if (const FileLock lock(lock_path, true); lock) {
        return readLockedBook(directory_);
    }
    if (failure) {
        std::rethrow_exception(failure);
    }
    return std::move(*book);
}

Grade CsvStore::record(const std::string& offering_id, const std::string& student_id,
                       const std::string& teacher_id, const GradeChanges& changes) const {
    return std::move(*recordWithRevision(offering_id, student_id, teacher_id, changes).after);
}

GradeRevision CsvStore::recordWithRevision(const std::string& offering_id, const std::string& student_id,
                                           const std::string& teacher_id, const GradeChanges& changes) const {
    // 快照与成绩修改在同一个文件锁内，防止撤销覆盖其他进程的写入。
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    GradeRevision revision{student_id, book.gradeForStudent(offering_id, student_id), std::nullopt};
    revision.after = book.record(offering_id, student_id, teacher_id, changes);
    writeRows(directory_ / "grades.csv", grade_header, book.grades(), encodeGrade);
    return revision;
}

GradeFormula CsvStore::setFormula(GradeFormula formula) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.setFormula(std::move(formula));
    writeRows(directory_ / "grade_formulas.csv", formula_header, book.data_.grade_formulas, [](const GradeFormula& row) {
        return Row{row.offering_id, row.expression, row.updated_by, row.updated_at};
    });
    return saved;
}

FormulaApplication CsvStore::applyFormula(const std::string& id, const std::string& teacher, const ExamScores& exams,
                                          const std::optional<std::string>& expected_expression) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    if (expected_expression) {
        const auto current = book.gradeFormula(id, teacher);
        if (!current || current->expression != *expected_expression) {
            throw std::invalid_argument("已保存公式发生变化，请重新试算。");
        }
    }
    auto result = book.applyFormula(id, teacher, exams);
    if (!result.edits.empty()) writeRows(directory_ / "grades.csv", grade_header, book.grades(), encodeGrade);
    return result;
}

void CsvStore::restoreGrades(const std::string& id, const std::string& teacher, const GradeBatch& edits, bool redo) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    book.restoreGrades(id, teacher, edits, redo);
    if (!edits.empty()) writeRows(directory_ / "grades.csv", grade_header, book.grades(), encodeGrade);
}

CoursePrerequisite CsvStore::addPrerequisite(CoursePrerequisite prerequisite) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.addPrerequisite(std::move(prerequisite));
    writeRows(directory_ / "prerequisites.csv", prerequisite_header, book.data_.prerequisites, [](const CoursePrerequisite& row) {
        return Row{row.prereq_course_id, row.course_id, std::to_string(row.duration_terms)};
    });
    return saved;
}

Lesson CsvStore::addLesson(Lesson lesson) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.addLesson(std::move(lesson));
    writeRows(directory_ / "lessons.csv", lesson_header, book.lessons(), [](const Lesson& row) {
        return Row{row.id, row.offering_id, row.teacher_id, row.date, row.topic};
    });
    return saved;
}

Attendance CsvStore::recordAttendance(Attendance attendance) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.recordAttendance(std::move(attendance));
    writeRows(directory_ / "attendance.csv", attendance_header, book.attendance(),
        [](const Attendance& row) {
            return Row{row.lesson_id, row.student_id, std::string(attendanceStatusName(row.status)),
                       row.recorded_by};
        });
    return saved;
}

Homework CsvStore::addHomework(Homework homework) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.addHomework(std::move(homework));
    writeRows(directory_ / "homeworks.csv", homework_header, book.homeworks(), [](const Homework& row) {
        return Row{row.id, row.offering_id, row.teacher_id, row.title, row.description, row.due_at};
    });
    return saved;
}

HomeworkSubmission CsvStore::submitHomework(HomeworkSubmission submission) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.submitHomework(std::move(submission));
    writeRows(directory_ / "homework_submissions.csv", submission_header, book.submissions(), encodeSubmission);
    return saved;
}

HomeworkReview CsvStore::reviewHomework(const std::string& homework_id, const std::string& student_id,
                                        const std::string& teacher_id, Score score, std::string feedback) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.reviewHomework(homework_id, student_id, teacher_id, score, std::move(feedback));
    const PendingReview review{encodeRows(submission_header, book.submissions(), encodeSubmission),
                               encodeRows(grade_header, book.grades(), encodeGrade)};
    std::string journal;
    appendRow(journal, review_header);
    appendRow(journal, {review.submissions, review.grades});
    TemporaryFile(directory_ / review_journal).replace(directory_ / review_journal, journal);
    applyReview(directory_, review);
    return saved;
}

StudentRecord CsvStore::addStudentRecord(StudentRecord record) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.addStudentRecord(std::move(record));
    writeRows(directory_ / "student_records.csv", student_record_header, book.data_.student_records,
        [](const StudentRecord& row) {
            return Row{row.id, row.student_id, std::string(studentRecordKindName(row.kind)), row.date,
                       row.title, row.description, row.offering_id,
                       row.severity ? std::string(recordSeverityName(*row.severity)) : "", row.recorded_by};
        });
    return saved;
}

Question CsvStore::askQuestion(Question question) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.askQuestion(std::move(question));
    writeRows(directory_ / "questions.csv", question_header, book.data_.questions, encodeQuestion);
    return saved;
}

Question CsvStore::answerQuestion(const std::string& question_id, QuestionAnswer answer) const {
    // 加锁后读取最新答复，两个并发的首次答复只能有一个取得归属。
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.answerQuestion(question_id, std::move(answer));
    writeRows(directory_ / "questions.csv", question_header, book.data_.questions, encodeQuestion);
    return saved;
}

TutoringSession CsvStore::addTutoring(TutoringSession session) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.addTutoring(std::move(session));
    writeTutoring(directory_ / "tutoring.csv", book.data_.tutoring);
    return saved;
}

TutoringSession CsvStore::editTutoring(const std::string& id, const std::string& teacher_id,
                                       TutoringDetails details, ds::SeqList<std::string> student_ids) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.editTutoring(id, teacher_id, std::move(details), std::move(student_ids));
    writeTutoring(directory_ / "tutoring.csv", book.data_.tutoring);
    return saved;
}

TeacherEvaluation CsvStore::recordTeacherEvaluation(TeacherEvaluation evaluation) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.recordTeacherEvaluation(std::move(evaluation));
    writeRows(directory_ / "teacher_evaluations.csv", evaluation_header, book.data_.teacher_evaluations,
        [](const TeacherEvaluation& row) {
            return Row{row.offering_id, row.teacher_id, row.student_id, std::to_string(row.score),
                       row.comment, row.updated_at, "100"};
        });
    return saved;
}

Notification CsvStore::publishNotification(NotificationMessage message) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto saved = book.publishNotification(std::move(message));
    writeNotifications(directory_ / "notifications.csv", book.data_.notifications);
    return saved;
}

NotificationReceipt CsvStore::openNotification(const std::string& id, const NotificationRecipient& recipient,
                                                std::string read_at) const {
    const FileLock lock(directory_ / ".grades.lock");
    auto book = readLockedBook(directory_);
    auto result = book.openNotification(id, recipient, std::move(read_at));
    if (result.newly_read) {
        writeNotifications(directory_ / "notifications.csv", book.data_.notifications);
    }
    return std::move(result.receipt);
}

}  // namespace teaching
