#include "teaching/csv_store.hpp"
#include "beijing_time.hpp"

#include <charconv>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

using namespace teaching;

void usage(std::ostream& output) {
    output << R"(Usage:
  teaching DATA_DIR offering OFFERING_ID
  teaching DATA_DIR student STUDENT_ID
  teaching DATA_DIR teacher TEACHER_ID
  teaching DATA_DIR search KEYWORD
  teaching DATA_DIR score OFFERING_ID TOTAL
  teaching DATA_DIR rank OFFERING_ID
  teaching DATA_DIR record OFFERING_ID STUDENT_ID TEACHER_ID [--regular SCORE] [--total SCORE]
  teaching DATA_DIR lesson-add OFFERING_ID LESSON_ID TEACHER_ID YYYY-MM-DD TOPIC
  teaching DATA_DIR lessons OFFERING_ID
  teaching DATA_DIR attendance-record LESSON_ID STUDENT_ID TEACHER_ID STATUS
  teaching DATA_DIR attendance LESSON_ID
  teaching DATA_DIR student-attendance STUDENT_ID
  teaching DATA_DIR homework-add OFFERING_ID HOMEWORK_ID TEACHER_ID "YYYY-MM-DD HH:MM" TITLE DESCRIPTION
  teaching DATA_DIR homeworks OFFERING_ID
  teaching DATA_DIR homework-submit HOMEWORK_ID STUDENT_ID --text ANSWER
  teaching DATA_DIR homework-submit HOMEWORK_ID STUDENT_ID --file-ref PATH
  teaching DATA_DIR homework-review HOMEWORK_ID STUDENT_ID TEACHER_ID SCORE FEEDBACK
  teaching DATA_DIR homework HOMEWORK_ID
  teaching DATA_DIR student-homework STUDENT_ID
  teaching DATA_DIR profile-add STAFF_ID RECORD_ID STUDENT_ID KIND YYYY-MM-DD TITLE DESCRIPTION [--offering OFFERING_ID] [--severity SEVERITY]
  teaching DATA_DIR student-profile STUDENT_ID [--staff STAFF_ID]
  teaching DATA_DIR gpa-rank [OFFERING_ID]
  teaching DATA_DIR adverse-rank STAFF_ID [OFFERING_ID]
  teaching DATA_DIR question-add OFFERING_ID QUESTION_ID STUDENT_ID TITLE BODY
  teaching DATA_DIR question-answer QUESTION_ID TEACHER_ID BODY
  teaching DATA_DIR question QUESTION_ID (--student STUDENT_ID | --teacher TEACHER_ID)
  teaching DATA_DIR questions OFFERING_ID TEACHER_ID [pending|answered]
  teaching DATA_DIR student-questions STUDENT_ID
  teaching DATA_DIR tutoring-add OFFERING_ID TUTORING_ID TEACHER_ID YYYY-MM-DD TOPIC SUMMARY STUDENT_ID...
  teaching DATA_DIR tutoring-edit TUTORING_ID TEACHER_ID YYYY-MM-DD TOPIC SUMMARY STUDENT_ID...
  teaching DATA_DIR tutoring OFFERING_ID TEACHER_ID
  teaching DATA_DIR student-tutoring STUDENT_ID
  teaching DATA_DIR evaluation-record OFFERING_ID TEACHER_ID STUDENT_ID SCORE [COMMENT]
  teaching DATA_DIR student-evaluations STUDENT_ID
  teaching DATA_DIR teacher-evaluation TEACHER_ID (--offering OFFERING_ID | --course COURSE_ID)
  teaching DATA_DIR evaluation-details STAFF_ID (--offering OFFERING_ID | --course COURSE_ID)
  teaching DATA_DIR evaluation-rank STAFF_ID (--offering OFFERING_ID | --course COURSE_ID)
  teaching DATA_DIR teachers-by-course [COURSE_ID]
  teaching DATA_DIR students-by-course [COURSE_ID]
  teaching DATA_DIR notice-preview STAFF_ID (--all | --offering OFFERING_ID) (teachers|students|both)
  teaching DATA_DIR notice-publish STAFF_ID NOTICE_ID UNIT TITLE BODY (--all | --offering OFFERING_ID) (teachers|students|both)
  teaching DATA_DIR notice-inbox (teacher|student) PERSON_ID [unread|read]
  teaching DATA_DIR notice-open NOTICE_ID (teacher|student) PERSON_ID
  teaching DATA_DIR notice-mail NOTICE_ID (teacher|student) PERSON_ID
  teaching DATA_DIR notice-deliveries STAFF_ID NOTICE_ID
  teaching DATA_DIR prereq-add PREREQ COURSE [TERMS]
  teaching DATA_DIR prereq-deps COURSE
  teaching DATA_DIR topo-sort
  teaching DATA_DIR critical-path
  teaching DATA_DIR learning-path STUDENT TARGET
  teaching DATA_DIR learning-path --completed TARGET [COURSE ...]
  teaching DATA_DIR formula-set OFFERING TEACHER EXPRESSION
  teaching DATA_DIR formula-preview OFFERING TEACHER [STUDENT=SCORE ...]
  teaching DATA_DIR formula-apply OFFERING TEACHER [STUDENT=SCORE ...]
  teaching DATA_DIR grade-range OFFERING LOW HIGH
  teaching DATA_DIR merge-offerings FIRST SECOND [--total]
  teaching DATA_DIR grade-matrix [--transpose]
  teaching DATA_DIR huffman-tiers [OFFERING]
  teaching DATA_DIR course-outline COURSE [--iterative]
  teaching DATA_DIR roll-call OFFERING STEP COUNT [OFFSET]

Use - to clear a score. Omit a flag to keep that score unchanged.
Attendance status: present, late, absent, excused.
Homework deadlines, submissions, questions, answers and evaluations use Beijing time (UTC+08:00).
Student record types: award, competition, exchange, adverse.
Adverse record severity: mild, moderate, severe.
)";
}

std::string displayScore(const std::optional<Score>& score) {
    return score ? score->format() : "-";
}

std::string displayHundredths(const std::optional<int>& value) {
    if (!value) {
        return "-";
    }
    const int fraction = *value % 100;
    return std::to_string(*value / 100) + '.' + (fraction < 10 ? "0" : "") + std::to_string(fraction);
}

void printGrade(const std::optional<Grade>& grade) {
    // 查询结果用短横线显示未录入项，数值 0 分仍显示为 0.00。
    if (grade) {
        std::cout << displayScore(grade->regular) << '\t' << displayScore(grade->total)
                  << '\t' << grade->recorded_by << '\n';
    } else {
        std::cout << "-\t-\t-\n";
    }
}

void printRows(const ds::SeqList<GradeRow>& rows) {
    std::cout << "Student ID\tName\tRegular\tTotal\tRecorded by\n";
    for (const auto& row : rows) {
        std::cout << row.student.id << '\t' << row.student.name << '\t';
        printGrade(row.grade);
    }
}

void printOffering(const GradeBook& book, const Offering& offering) {
    std::cout << offering.id << '\t' << book.course(offering.course_id).name
              << '\t' << offering.term << '\t' << offering.section << '\n';
}

void printTeacher(const GradeBook& book, const Person& teacher) {
    std::cout << "Teacher\t" << teacher.id << '\t' << teacher.name << '\n';
    for (const auto& offering : book.offeringsForTeacher(teacher.id)) {
        printOffering(book, offering);
    }
}

void printStudent(const GradeBook& book, const Person& student) {
    std::cout << "Student\t" << student.id << '\t' << student.name << '\n';
    std::cout << "Offering\tCourse\tRegular\tTotal\tRecorded by\n";
    for (const auto& offering : book.offeringsForStudent(student.id)) {
        std::cout << offering.id << '\t' << book.course(offering.course_id).name << '\t';
        printGrade(book.gradeForStudent(offering.id, student.id));
    }
}

void printSearch(const GradeBook& book, std::string_view keyword) {
    const auto matches = book.search(keyword);
    for (const auto& teacher : matches.teachers) {
        printTeacher(book, teacher);
    }
    for (const auto& student : matches.students) {
        printStudent(book, student);
    }
    for (const auto& course : matches.courses) {
        std::cout << "Course\t" << course.id << '\t' << course.name << '\n';
        for (const auto& offering : book.offeringsForCourse(course.id)) {
            printOffering(book, offering);
        }
    }
    std::cout << "Matches\t" << matches.teachers.size() + matches.students.size() + matches.courses.size()
              << '\n';
}

void printLesson(const Lesson& lesson) {
    std::cout << lesson.id << '\t' << lesson.offering_id << '\t' << lesson.date << '\t'
              << lesson.teacher_id << '\t' << lesson.topic << '\n';
}

std::string_view displayAttendance(const std::optional<Attendance>& attendance) {
    return attendance ? attendanceStatusName(attendance->status) : "unrecorded";
}

void printClassAttendance(const GradeBook& book, const std::string& lesson_id) {
    printLesson(book.lesson(lesson_id));
    std::cout << "Student ID\tName\tStatus\tRecorded by\n";

    ds::AvlMap<std::string_view, std::size_t> counts;
    for (const auto& row : book.attendanceForLesson(lesson_id)) {
        const auto status = displayAttendance(row.attendance);
        ++counts[status];
        std::cout << row.student.id << '\t' << row.student.name << '\t' << status << '\t'
                  << (row.attendance ? row.attendance->recorded_by : "-") << '\n';
    }
    std::cout << "Counts";
    for (const auto status : {"present", "late", "absent", "excused", "unrecorded"}) {
        std::cout << '\t' << status << '=' << counts[status];
    }
    std::cout << '\n';
}

void printStudentAttendance(const GradeBook& book, const std::string& student_id) {
    const auto& student = book.student(student_id);
    std::cout << "Student\t" << student.id << '\t' << student.name << '\n';
    std::cout << "Lesson\tOffering\tDate\tTopic\tStatus\tRecorded by\n";
    for (const auto& row : book.attendanceForStudent(student_id)) {
        std::cout << row.lesson.id << '\t' << row.lesson.offering_id << '\t'
                  << row.lesson.date << '\t' << row.lesson.topic << '\t'
                  << displayAttendance(row.attendance) << '\t'
                  << (row.attendance ? row.attendance->recorded_by : "-") << '\n';
    }
}

void printHomework(const Homework& work) {
    std::cout << work.id << '\t' << work.offering_id << '\t' << work.teacher_id << '\t'
              << work.due_at << '\t' << work.title << '\t' << work.description << '\n';
}

void printSubmission(const Homework& work, const std::optional<HomeworkSubmission>& submission) {
    if (!submission) {
        std::cout << "unsubmitted\t-\t-\t-\t-\t-\t-\t-\n";
        return;
    }
    std::cout << (submission->score ? "reviewed" : "submitted") << '\t'
              << (isLate(work, *submission) ? "late" : "on-time") << '\t' << submission->submitted_at
              << '\t' << submission->kind << '\t' << submission->content << '\t'
              << displayScore(submission->score) << '\t'
              << (submission->reviewed_by.empty() ? "-" : submission->reviewed_by) << '\t'
              << submission->feedback << '\n';
}

void printHomeworkRoster(const GradeBook& book, const std::string& homework_id) {
    const auto& work = book.homework(homework_id);
    printHomework(work);
    std::cout << "Student ID\tName\tStatus\tTiming\tSubmitted at\tKind\tContent\tScore\tReviewed by\tFeedback\n";
    for (const auto& row : book.homeworkRoster(homework_id)) {
        std::cout << row.student.id << '\t' << row.student.name << '\t';
        printSubmission(work, row.submission);
    }
}

void printStudentHomework(const GradeBook& book, const std::string& student_id) {
    const auto& student = book.student(student_id);
    std::cout << "Student\t" << student.id << '\t' << student.name << '\n';
    std::cout << "Homework\tOffering\tTitle\tDeadline\tStatus\tTiming\tSubmitted at\tKind\tContent\tScore\tReviewed by\tFeedback\n";
    for (const auto& row : book.homeworkForStudent(student_id)) {
        const auto& work = row.homework;
        std::cout << work.id << '\t' << work.offering_id << '\t' << work.title << '\t' << work.due_at << '\t';
        printSubmission(work, row.submission);
    }
}

std::string_view displaySeverity(const std::optional<RecordSeverity>& severity) {
    return severity ? recordSeverityName(*severity) : "-";
}

void printGpa(const ProjectGpa& gpa) {
    if (gpa.hundredths) {
        std::cout << displayHundredths(gpa.hundredths) << "\t-\n";
    } else if (gpa.missing_credit_courses.empty()) {
        std::cout << "-\tno-total\n";
    } else {
        std::cout << "-\tmissing-credits";
        for (const auto& id : gpa.missing_credit_courses) {
            std::cout << ' ' << id;
        }
        std::cout << '\n';
    }
}

void printStudentProfile(const GradeBook& book, const std::string& student_id,
                         const std::optional<std::string>& staff_id) {
    const auto records = book.studentRecords(student_id, staff_id);
    const auto& student = book.student(student_id);
    std::cout << "Student\t" << student.id << '\t' << student.name << '\n';
    std::cout << "项目绩点\t";
    printGpa(book.projectGpa(student_id));
    std::cout << "Record\tType\tDate\tTitle\tDescription\tOffering\tSeverity\tRecorded by\n";
    for (const auto& row : records) {
        std::cout << row.id << '\t' << studentRecordKindName(row.kind) << '\t' << row.date << '\t'
                  << row.title << '\t' << row.description << '\t'
                  << (row.offering_id.empty() ? "-" : row.offering_id) << '\t'
                  << displaySeverity(row.severity) << '\t'
                  << (row.recorded_by.empty() ? "-" : row.recorded_by) << '\n';
    }
}

void printGpaRanking(const GradeBook& book, const std::optional<std::string>& offering_id) {
    const auto rows = book.gpaRanking(offering_id);
    std::cout << "Rank\tStudent ID\tName\t项目绩点\tStatus\n";
    bool unranked = false;
    for (const auto& row : rows) {
        if (!row.rank && !unranked) {
            std::cout << "Unranked\n";
            unranked = true;
        }
        std::cout << (row.rank ? std::to_string(*row.rank) : "-") << '\t' << row.student.id << '\t'
                  << row.student.name << '\t';
        printGpa(row.gpa);
    }
}

void printAdverseRanking(const GradeBook& book, const std::string& staff_id,
                         const std::optional<std::string>& offering_id) {
    const auto rows = book.adverseRanking(staff_id, offering_id);
    std::cout << "Student ID\tName\tHighest severity\tRecord count\n";
    for (const auto& row : rows) {
        std::cout << row.student.id << '\t' << row.student.name << '\t'
                  << displaySeverity(row.highest_severity) << '\t' << row.record_count << '\n';
    }
}

StudentRecord parseStudentRecord(int argc, char* argv[]) {
    if (argc != 10 && argc != 12 && argc != 14) {
        throw std::invalid_argument("profile-add requires staff, record, student, type, date, title and description");
    }
    StudentRecord row{argv[4], argv[5], parseStudentRecordKind(argv[6]), argv[7], argv[8], argv[9],
                      "", std::nullopt, argv[3]};
    for (int index = 10; index < argc; index += 2) {
        const std::string_view flag = argv[index];
        const std::string_view value = argv[index + 1];
        if (flag == "--offering" && row.offering_id.empty() && !value.empty()) {
            row.offering_id = value;
        } else if (flag == "--severity" && !row.severity) {
            row.severity = parseRecordSeverity(value);
        } else {
            throw std::invalid_argument("invalid or duplicate profile-add flag: " + std::string(flag));
        }
    }
    return row;
}

void runProfileRead(const CsvStore& store, std::string_view command, int argc, char* argv[]) {
    if (command == "student-profile") {
        if (argc != 4 && (argc != 6 || std::string_view(argv[4]) != "--staff")) {
            throw std::invalid_argument("student-profile requires a student ID and optional --staff STAFF_ID");
        }
        const auto staff = argc == 6 ? std::optional<std::string>(argv[5]) : std::nullopt;
        printStudentProfile(store.load(), argv[3], staff);
    } else if (command == "gpa-rank") {
        if (argc != 3 && argc != 4) {
            throw std::invalid_argument("gpa-rank accepts one optional offering ID");
        }
        printGpaRanking(store.load(), argc == 4 ? std::optional<std::string>(argv[3]) : std::nullopt);
    } else {
        if (argc != 4 && argc != 5) {
            throw std::invalid_argument("adverse-rank requires a staff ID and optional offering ID");
        }
        printAdverseRanking(store.load(), argv[3], argc == 5 ? std::optional<std::string>(argv[4]) : std::nullopt);
    }
}

void printQuestionHeader() {
    std::cout << "Question\tOffering\tStudent\tStatus\tSubmitted at\tTitle\tBody"
                 "\tAnswer teacher\tAnswer updated at\tAnswer\n";
}

void printQuestion(const Question& row) {
    std::cout << row.id << '\t' << row.offering_id << '\t' << row.student_id << '\t'
              << (row.answer ? "answered" : "pending") << '\t' << row.submitted_at << '\t'
              << row.title << '\t' << row.body << '\t';
    if (row.answer) {
        std::cout << row.answer->teacher_id << '\t' << row.answer->updated_at << '\t' << row.answer->body;
    } else {
        std::cout << "-\t-\t-";
    }
    std::cout << '\n';
}

void printQuestions(const ds::SeqList<Question>& rows) {
    printQuestionHeader();
    for (const auto& row : rows) {
        printQuestion(row);
    }
}

void printTutoringOverview(const TutoringOverview& row) {
    std::cout << row.id << '\t' << row.offering_id << '\t' << row.teacher_id << '\t'
              << row.details.date << '\t' << row.details.topic << '\t' << row.details.summary;
}

void runGuidanceRead(const CsvStore& store, std::string_view command, int argc, char* argv[]) {
    const auto book = store.load();
    if (command == "question") {
        if (argc != 6) {
            throw std::invalid_argument("question requires an ID and --student or --teacher with a requester ID");
        }
        const std::string_view role = argv[4];
        if (role != "--student" && role != "--teacher") {
            throw std::invalid_argument("question requester must be --student or --teacher");
        }
        const auto& row = role == "--student" ? book.questionForStudent(argv[3], argv[5])
                                               : book.questionForTeacher(argv[3], argv[5]);
        printQuestionHeader();
        printQuestion(row);
    } else if (command == "questions") {
        if (argc != 5 && argc != 6) {
            throw std::invalid_argument("questions requires an offering, teacher and optional status");
        }
        std::optional<QuestionStatus> status;
        if (argc == 6) {
            const std::string_view filter = argv[5];
            if (filter != "pending" && filter != "answered") {
                throw std::invalid_argument("question status must be pending or answered");
            }
            status = filter == "pending" ? QuestionStatus::pending : QuestionStatus::answered;
        }
        printQuestions(book.questionsForTeacher(argv[3], argv[4], status));
    } else if (command == "student-questions") {
        if (argc != 4) {
            throw std::invalid_argument("student-questions requires a student ID");
        }
        printQuestions(book.questionsForStudent(argv[3]));
    } else if (command == "tutoring") {
        if (argc != 5) {
            throw std::invalid_argument("tutoring requires an offering and teacher ID");
        }
        const auto rows = book.tutoringForTeacher(argv[3], argv[4]);
        std::cout << "Tutoring\tOffering\tTeacher\tDate\tTopic\tSummary\tParticipants\n";
        for (const auto& row : rows) {
            printTutoringOverview(row.overview);
            for (const auto& student_id : row.student_ids) {
                std::cout << '\t' << student_id;
            }
            std::cout << '\n';
        }
    } else {
        if (argc != 4) {
            throw std::invalid_argument("student-tutoring requires a student ID");
        }
        const auto rows = book.tutoringForStudent(argv[3]);
        std::cout << "Tutoring\tOffering\tTeacher\tDate\tTopic\tSummary\n";
        for (const auto& row : rows) {
            printTutoringOverview(row);
            std::cout << '\n';
        }
    }
}

EvaluationScope parseEvaluationScope(std::string_view flag, const std::string& id) {
    if (flag == "--offering") {
        return {EvaluationScopeKind::offering, id};
    }
    if (flag == "--course") {
        return {EvaluationScopeKind::course, id};
    }
    throw std::invalid_argument("evaluation scope must be --offering or --course");
}

void printEvaluations(const ds::SeqList<TeacherEvaluation>& rows) {
    std::cout << "Offering\tTeacher ID\tStudent ID\tScore\tUpdated at\tComment\n";
    for (const auto& row : rows) {
        std::cout << row.offering_id << '\t' << row.teacher_id << '\t' << row.student_id << '\t'
                  << row.score << '\t' << row.updated_at << '\t' << row.comment << '\n';
    }
}

void printEvaluationSummary(const TeacherEvaluationSummary& summary) {
    std::cout << summary.teacher.id << '\t' << summary.teacher.name << '\t'
              << displayHundredths(summary.average_hundredths) << '\t' << summary.count << '\n';
}

void runEvaluationRead(const CsvStore& store, std::string_view command, int argc, char* argv[]) {
    if (command == "student-evaluations") {
        if (argc != 4) {
            throw std::invalid_argument("student-evaluations requires a student ID");
        }
        printEvaluations(store.load().evaluationsForStudent(argv[3]));
        return;
    }
    if (argc != 6) {
        throw std::invalid_argument("evaluation query requires a requester ID and --offering or --course with an ID");
    }
    const auto scope = parseEvaluationScope(argv[4], argv[5]);
    const auto book = store.load();
    if (command == "teacher-evaluation") {
        const auto summary = book.teacherEvaluationSummary(argv[3], scope);
        std::cout << "Teacher ID\tName\tAverage\tCount\n";
        printEvaluationSummary(summary);
    } else if (command == "evaluation-details") {
        printEvaluations(book.evaluationDetails(argv[3], scope));
    } else {
        const auto rows = book.evaluationRanking(argv[3], scope);
        std::cout << "Rank\tTeacher ID\tName\tAverage\tCount\n";
        bool unranked = false;
        for (const auto& row : rows) {
            if (!row.rank && !unranked) {
                std::cout << "Unranked\n";
                unranked = true;
            }
            std::cout << (row.rank ? std::to_string(*row.rank) : "-") << '\t';
            printEvaluationSummary(row.summary);
        }
    }
}

void printPeopleByCourse(const CsvStore& store, bool teachers, int argc, char* argv[]) {
    if (argc != 3 && argc != 4) {
        throw std::invalid_argument("course roster accepts one optional course ID");
    }
    const auto course = argc == 4 ? std::optional<std::string>(argv[3]) : std::nullopt;
    const auto book = store.load();
    const auto rows = teachers ? book.teachersByCourse(course) : book.studentsByCourse(course);
    std::cout << "Course ID\tCourse\tOffering\tTerm\tSection\t"
              << (teachers ? "Teacher ID" : "Student ID") << "\tName\n";
    for (const auto& row : rows) {
        const auto& offering = row.offering;
        std::cout << offering.course_id << '\t' << book.course(offering.course_id).name << '\t'
                  << offering.id << '\t' << offering.term << '\t' << offering.section << '\t'
                  << row.person.id << '\t' << row.person.name << '\n';
    }
}

NotificationTarget parseNoticeTarget(int argc, char* argv[], int first) {
    const auto remaining = argc - first;
    if (remaining == 2 && std::string_view(argv[first]) == "--all") {
        return {"", parseNotificationAudience(argv[first + 1])};
    }
    if (remaining == 3 && std::string_view(argv[first]) == "--offering" && argv[first + 1][0] != '\0') {
        return {argv[first + 1], parseNotificationAudience(argv[first + 2])};
    }
    throw std::invalid_argument("notice target requires --all or --offering OFFERING_ID, followed by an audience");
}

void printNoticeMessage(const NotificationMessage& message) {
    std::cout << "Notice\t" << message.id << '\n'
              << "Unit\t" << message.publishing_unit << '\n'
              << "Publisher\t" << message.publisher_id << '\n'
              << "Published at\t" << message.published_at << '\n'
              << "Title\t" << message.title << '\n'
              << "Body\t" << message.body << '\n';
}

void printNoticeDelivery(const NotificationDelivery& delivery) {
    std::cout << recipientRoleName(delivery.recipient.role) << '\t' << delivery.recipient.id << '\t';
    if (delivery.email.empty()) {
        std::cout << "-\tskipped\tmissing-email";
    } else {
        std::cout << delivery.email << "\tsimulated\t-";
    }
    std::cout << '\t' << (delivery.read_at.empty() ? "-" : delivery.read_at) << '\n';
}

void printNoticeDeliveryHeader() {
    std::cout << "Role\tRecipient\tEmail\tMail status\tReason\tFirst read at\n";
}

void runNoticeCommand(const CsvStore& store, std::string_view command, int argc, char* argv[]) {
    if (command == "notice-preview") {
        const auto target = parseNoticeTarget(argc, argv, 4);
        const auto preview = store.load().previewNotification(argv[3], target);
        std::cout << "Scope\t" << (target.offering_id.empty() ? "all" : target.offering_id) << '\n'
                  << "Audience\t" << notificationAudienceName(target.audience) << '\n'
                  << "Teachers\t" << preview.teachers << '\n'
                  << "Students\t" << preview.students << '\n'
                  << "Recipients\t" << preview.teachers + preview.students << '\n'
                  << "Missing email\t" << preview.missing_email << '\n';
    } else if (command == "notice-publish") {
        const auto target = parseNoticeTarget(argc, argv, 8);
        const auto saved = store.publishNotification(
            {argv[4], argv[3], argv[5], argv[6], argv[7], beijingTimeNow(), target});
        std::cout << "Saved\t" << saved.message.id << "\tRecipients\t" << saved.deliveries.size() << '\n';
    } else if (command == "notice-inbox") {
        if (argc != 5 && argc != 6) {
            throw std::invalid_argument("notice-inbox requires recipient role, ID and optional read filter");
        }
        const NotificationRecipient recipient{parseRecipientRole(argv[3]), argv[4]};
        std::optional<bool> read;
        if (argc == 6) {
            const std::string_view filter = argv[5];
            if (filter != "read" && filter != "unread") {
                throw std::invalid_argument("notice filter must be read or unread");
            }
            read = filter == "read";
        }
        const auto rows = store.load().notificationInbox(recipient, read);
        std::cout << "Notice\tUnit\tTitle\tPublished at\tStatus\tFirst read at\n";
        for (const auto& row : rows) {
            std::cout << row.id << '\t' << row.publishing_unit << '\t' << row.title << '\t'
                      << row.published_at << '\t';
            if (row.read_at.empty()) {
                std::cout << "unread\t-\n";
            } else {
                std::cout << "read\t" << row.read_at << '\n';
            }
        }
    } else if (command == "notice-deliveries") {
        if (argc != 5) {
            throw std::invalid_argument("notice-deliveries requires a staff ID and notice ID");
        }
        const auto book = store.load();
        const auto& notice = book.notificationForStaff(argv[3], argv[4]);
        printNoticeMessage(notice.message);
        printNoticeDeliveryHeader();
        for (const auto& delivery : notice.deliveries) {
            printNoticeDelivery(delivery);
        }
    } else {
        if (argc != 6) {
            throw std::invalid_argument("notice lookup requires a notice ID, recipient role and recipient ID");
        }
        const NotificationRecipient recipient{parseRecipientRole(argv[4]), argv[5]};
        if (command == "notice-open") {
            const auto receipt = store.openNotification(argv[3], recipient, beijingTimeNow());
            printNoticeMessage(receipt.message);
            std::cout << "First read at\t" << receipt.delivery.read_at << '\n';
        } else {
            const auto receipt = store.load().notificationMailPreview(argv[3], recipient);
            std::cout << "Simulated mail preview\n";
            printNoticeMessage(receipt.message);
            printNoticeDeliveryHeader();
            printNoticeDelivery(receipt.delivery);
        }
    }
}

// 录入选项成对解析。省略选项表示保留原值，显式传入 "-" 表示清空。
GradeChanges parseChanges(int argc, char* argv[]) {
    if (argc != 8 && argc != 10) {
        throw std::invalid_argument("record requires an offering, student, teacher, and one or two score flags");
    }
    GradeChanges changes;
    for (int index = 6; index < argc; index += 2) {
        const std::string_view flag = argv[index];
        if (flag != "--regular" && flag != "--total") {
            throw std::invalid_argument("unknown score flag: " + std::string(flag));
        }
        auto& change = flag == "--regular" ? changes.regular : changes.total;
        if (change.requested) {
            throw std::invalid_argument("duplicate score flag: " + std::string(flag));
        }
        change.requested = true;
        const std::string_view value = argv[index + 1];
        if (value != "-") {
            change.value = Score::parse(value);
        }
    }
    return changes;
}

template<class Integer>
Integer parseInteger(std::string_view text, const char* field) {
    Integer value{};
    const auto* end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end) throw std::invalid_argument(std::string("invalid ") + field);
    return value;
}

void printIdList(const char* label, const ds::SeqList<std::string>& values) {
    std::cout << label;
    for (const auto& value : values) std::cout << '\t' << value;
    std::cout << '\n';
}

ExamScores parseExamScores(int argc, char* argv[], int first) {
    ExamScores scores;
    for (int i = first; i < argc; ++i) {
        const std::string input = argv[i];
        const auto equals = input.find('=');
        if (!equals || equals == std::string::npos) throw std::invalid_argument("用 STUDENT_ID=SCORE 填写期末分。");
        if (!scores.try_emplace(input.substr(0, equals), Score::parse(input.substr(equals + 1))).second) {
            throw std::invalid_argument("期末分含重复学号。");
        }
    }
    return scores;
}

void printFormulaResults(const FormulaPreview& preview) {
    printIdList("RPN", preview.postfix);
    std::cout << "Steps\t" << preview.steps << '\n';
    for (const auto& row : preview.rows) {
        std::cout << row.student.id << '\t' << (row.result ? row.result->format() : "-") << '\t' << row.missing << '\n';
    }
}

bool runAcademicWrite(const CsvStore& store, std::string_view command, int argc, char* argv[]) {
    if (command == "prereq-add") {
        if (argc != 5 && argc != 6) throw std::invalid_argument("prereq-add PREREQ COURSE [TERMS]");
        const auto edge = store.addPrerequisite({argv[3], argv[4], argc == 6 ? parseInteger<std::int64_t>(argv[5], "terms") : 1});
        std::cout << edge.prereq_course_id << '\t' << edge.course_id << '\t' << edge.duration_terms << '\n';
    } else if (command == "formula-set") {
        if (argc != 6) throw std::invalid_argument("formula-set OFFERING TEACHER EXPRESSION");
        const auto formula = store.setFormula({argv[3], argv[5], argv[4], beijingTimeNow()});
        std::cout << formula.offering_id << '\t' << formula.expression << '\n';
    } else if (command == "formula-apply") {
        if (argc < 5) throw std::invalid_argument("formula-apply OFFERING TEACHER [STUDENT=SCORE ...]");
        const auto result = store.applyFormula(argv[3], argv[4], parseExamScores(argc, argv, 5));
        printFormulaResults(result.preview);
        std::cout << "Updated\t" << result.edits.size() << '\n';
    } else return false;
    return true;
}

bool runAcademicRead(const CsvStore& store, std::string_view command, int argc, char* argv[]) {
    const auto requireArgs = [&](int expected) {
        if (argc != expected) throw std::invalid_argument("incorrect argument count; run teaching --help");
    };
    if (command == "prereq-deps") {
        requireArgs(4);
        const auto deps = store.load().courseDependencies(argv[3]);
        printIdList("Prerequisites DFS", deps.prerequisites_dfs);
        printIdList("Prerequisites BFS", deps.prerequisites_bfs);
        printIdList("Unlocks DFS", deps.unlocks_dfs);
        printIdList("Unlocks BFS", deps.unlocks_bfs);
    } else if (command == "topo-sort") {
        requireArgs(3);
        const auto plan = store.load().curriculumTopologicalPlan();
        for (auto index : plan.topology.order) {
            std::cout << plan.topology.layers[index] + 1 << '\t' << plan.graph.vertices()[index].value.id << '\n';
        }
    } else if (command == "critical-path") {
        requireArgs(3);
        const auto plan = store.load().curriculumCriticalPath();
        std::cout << "Minimum terms\t" << plan.schedule.duration << '\n';
        ds::SeqList<std::string> chain;
        for (const auto index : plan.schedule.path) chain.push_back(plan.graph.vertices()[index].value.id);
        printIdList("Path", chain);
        std::cout << "Course\tve\tvl\n";
        for (std::size_t i = 0; i < plan.graph.vertices().size(); ++i) {
            std::cout << plan.graph.vertices()[i].value.id << '\t' << plan.schedule.ve[i] << '\t' << plan.schedule.vl[i] << '\n';
        }
        std::cout << "From\tTo\te\tl\tSlack\n";
        for (const auto& row : plan.schedule.activities) {
            const auto& arc = plan.graph.arcs()[row.arc];
            std::cout << plan.graph.vertices()[arc.tail_vex].value.id << '\t' << plan.graph.vertices()[arc.head_vex].value.id
                      << '\t' << row.e << '\t' << row.l << '\t' << row.slack << '\n';
        }
    } else if (command == "learning-path") {
        if (argc < 5) throw std::invalid_argument("learning-path STUDENT TARGET 或 learning-path --completed TARGET [COURSE ...]");
        const auto book = store.load();
        const auto path = std::string_view(argv[3]) == "--completed"
            ? book.shortestLearningPath(ds::SeqList<std::string>(argv + 5, argv + argc), argv[4])
            : (requireArgs(5), book.shortestLearningPath(argv[3], argv[4]));
        printIdList("Path", path.path);
        std::cout << "Credits\t" << path.credits_hundredths / 100.0 << '\n';
        printIdList("Outstanding prerequisites", path.outstanding_prerequisites);
    } else if (command == "formula-preview") {
        if (argc < 5) throw std::invalid_argument("formula-preview OFFERING TEACHER [STUDENT=SCORE ...]");
        const auto preview = store.load().previewFormula(argv[3], argv[4], parseExamScores(argc, argv, 5));
        printFormulaResults(preview);
    } else if (command == "grade-range") {
        requireArgs(6);
        const auto result = store.load().gradeRange(argv[3], Score::parse(argv[4]), Score::parse(argv[5]));
        printRows(result.rows);
        std::cout << "AVL\t" << result.build.height << '\t' << result.query.comparisons << '\t'
                  << result.build.left_rotations << '\t' << result.build.right_rotations << '\n';
    } else if (command == "merge-offerings") {
        if (argc != 5 && (argc != 6 || std::string_view(argv[5]) != "--total")) {
            throw std::invalid_argument("merge-offerings FIRST SECOND [--total]");
        }
        const auto result = store.load().mergeOfferingGrades(argv[3], argv[4], argc == 6);
        std::cout << "Offering\tStudent\tName\tRegular\tTotal\tRecorded by\n";
        for (const auto& row : result.rows) {
            std::cout << row.offering_id << '\t' << row.row.student.id << '\t' << row.row.student.name << '\t';
            printGrade(row.row.grade);
        }
        std::cout << "Merge comparisons\t" << result.comparisons << '\n';
    } else if (command == "grade-matrix") {
        if (argc != 3 && (argc != 4 || std::string_view(argv[3]) != "--transpose")) {
            throw std::invalid_argument("grade-matrix [--transpose]");
        }
        const auto result = store.load().gradeSparseMatrix(argc == 4);
        std::cout << "Rows\t" << result.matrix.rows() << "\tColumns\t" << result.matrix.columns()
                  << "\tDensity\t" << result.matrix.density() << "\tSteps\t" << result.steps << '\n';
        for (const auto& item : result.matrix.triples()) {
            std::cout << result.rows[item.row] << '\t' << result.columns[item.col] << '\t' << item.value / 100.0 << '\n';
        }
        for (std::size_t i = 0; i < result.num.size(); ++i) {
            std::cout << "Column\t" << i << "\tnum\t" << result.num[i] << "\tcpot\t" << result.cpot[i] << '\n';
        }
    } else if (command == "huffman-tiers") {
        if (argc > 4) throw std::invalid_argument("huffman-tiers [OFFERING]");
        const auto result = store.load().huffmanGradeDecisionTree(argc == 4 ? std::optional<std::string>(argv[3]) : std::nullopt);
        const auto stats = result.tree.stats();
        std::cout << "WPL\t" << stats.wpl << "\tAverage\t" << stats.averageDepth()
                  << "\tSequential\t" << result.sequential_average << '\n';
        for (std::size_t i = 0; i < result.tree.leaves().size(); ++i) {
            const auto& leaf = result.tree.leaves()[i];
            std::cout << leaf.label << '\t' << leaf.weight << '\t' << result.tree.depths()[i] << '\n';
        }
    } else if (command == "course-outline") {
        if (argc != 4 && (argc != 5 || std::string_view(argv[4]) != "--iterative")) {
            throw std::invalid_argument("course-outline COURSE [--iterative]");
        }
        const auto outline = store.load().courseOutline(argv[3]);
        printIdList("DLR", argc == 5 ? outline.iterative_preorder : outline.preorder);
        printIdList("LDR", argc == 5 ? outline.iterative_postorder : outline.postorder);
        for (const auto& row : outline.nodes) {
            std::cout << row.node.node_id << '\t' << row.node.title << '\t' << row.node.hours
                      << '\t' << row.first_child << '\t' << row.next_sibling << '\n';
        }
    } else if (command == "roll-call") {
        if (argc != 6 && argc != 7) throw std::invalid_argument("roll-call OFFERING STEP COUNT [OFFSET]");
        auto students = store.load().rollCall(argv[3], argc == 7 ? parseInteger<std::size_t>(argv[6], "offset") : 0,
            parseInteger<std::size_t>(argv[5], "count"), parseInteger<std::size_t>(argv[4], "step"));
        for (const auto& student : students) std::cout << student.id << '\t' << student.name << '\n';
    } else return false;
    return true;
}

// 查询命令使用一次加载得到的成绩簿，结果由命令行层负责展示。
void runRead(const CsvStore& store, std::string_view command, int argc, char* argv[]) {
    if (argc != (command == "score" ? 5 : 4)) {
        throw std::invalid_argument("incorrect argument count; run teaching --help");
    }
    const auto book = store.load();
    const std::string argument = argv[3];
    if (command == "offering") {
        printOffering(book, book.offering(argument));
        const auto teachers = book.teachersForOffering(argument);
        std::cout << "Teachers\t" << teachers.size() << '\n';
        for (const auto& teacher : teachers) {
            std::cout << teacher.id << '\t' << teacher.name << '\n';
        }
        std::cout << "Students\t" << book.roster(argument).size() << '\n';
    } else if (command == "student") {
        printStudent(book, book.student(argument));
    } else if (command == "teacher") {
        printTeacher(book, book.teacher(argument));
    } else if (command == "search") {
        printSearch(book, argument);
    } else if (command == "score") {
        const auto matches = book.findTotal(argument, Score::parse(argv[4]));
        printRows(matches);
        std::cout << "Matches\t" << matches.size() << '\n';
    } else if (command == "rank") {
        printRows(book.rank(argument));
    } else if (command == "lessons") {
        std::cout << "Lesson\tOffering\tDate\tTeacher\tTopic\n";
        for (const auto& lesson : book.lessonsForOffering(argument)) {
            printLesson(lesson);
        }
    } else if (command == "attendance") {
        printClassAttendance(book, argument);
    } else if (command == "student-attendance") {
        printStudentAttendance(book, argument);
    } else if (command == "homeworks") {
        std::cout << "Homework\tOffering\tTeacher\tDeadline\tTitle\tDescription\n";
        for (const auto& work : book.homeworksForOffering(argument)) {
            printHomework(work);
        }
    } else if (command == "homework") {
        printHomeworkRoster(book, argument);
    } else if (command == "student-homework") {
        printStudentHomework(book, argument);
    } else {
        throw std::invalid_argument("unknown command: " + std::string(command));
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        usage(std::cout);
        return 0;
    }
    if (argc < 3) {
        usage(std::cerr);
        return 1;
    }
    try {
        const teaching::CsvStore store(argv[1]);
        const std::string_view command = argv[2];
        if (command == "record") {
            const auto changes = parseChanges(argc, argv);
            // 只有 CSV 保存成功后，才向用户输出 Saved。
            const auto grade = store.record(argv[3], argv[4], argv[5], changes);
            std::cout << "Saved\t" << grade.offering_id << '\t' << grade.student_id << '\t';
            printGrade(grade);
        } else if (command == "lesson-add") {
            if (argc != 8) {
                throw std::invalid_argument("lesson-add requires an offering, lesson, teacher, date and topic");
            }
            const auto lesson = store.addLesson({argv[4], argv[3], argv[5], argv[6], argv[7]});
            std::cout << "Saved\t";
            printLesson(lesson);
        } else if (command == "attendance-record") {
            if (argc != 7) {
                throw std::invalid_argument("attendance-record requires a lesson, student, teacher and status");
            }
            const auto status = teaching::parseAttendanceStatus(argv[6]);
            const auto attendance = store.recordAttendance({argv[3], argv[4], status, argv[5]});
            std::cout << "Saved\t" << attendance.lesson_id << '\t' << attendance.student_id
                      << '\t' << teaching::attendanceStatusName(attendance.status) << '\t'
                      << attendance.recorded_by << '\n';
        } else if (command == "homework-add") {
            if (argc != 9) {
                throw std::invalid_argument("homework-add requires an offering, homework, teacher, deadline, title and description");
            }
            const auto work = store.addHomework({argv[4], argv[3], argv[5], argv[7], argv[8], argv[6]});
            std::cout << "Saved\t";
            printHomework(work);
        } else if (command == "homework-submit") {
            if (argc != 7) {
                throw std::invalid_argument("homework-submit requires a homework, student and one submission");
            }
            const std::string_view flag = argv[5];
            if (flag != "--text" && flag != "--file-ref") {
                throw std::invalid_argument("submission flag must be --text or --file-ref");
            }
            const auto saved = store.submitHomework({argv[3], argv[4], flag == "--text" ? "text" : "file",
                                                     argv[6], beijingTimeNow(), std::nullopt, "", ""});
            std::cout << "Saved\t" << saved.homework_id << '\t' << saved.student_id << '\t'
                      << saved.submitted_at << '\n';
        } else if (command == "homework-review") {
            if (argc != 8) {
                throw std::invalid_argument("homework-review requires a homework, student, teacher, score and feedback");
            }
            const auto saved = store.reviewHomework(argv[3], argv[4], argv[5],
                                                    teaching::Score::parse(argv[6]), argv[7]);
            std::cout << "Saved\t" << saved.submission.homework_id << '\t' << saved.submission.student_id
                      << '\t' << displayScore(saved.submission.score) << "\tRegular\t"
                      << displayScore(saved.grade.regular) << '\n';
        } else if (command == "profile-add") {
            const auto saved = store.addStudentRecord(parseStudentRecord(argc, argv));
            std::cout << "Saved\t" << saved.id << '\t' << saved.student_id << '\t'
                      << teaching::studentRecordKindName(saved.kind) << '\n';
        } else if (command == "student-profile" || command == "gpa-rank" || command == "adverse-rank") {
            runProfileRead(store, command, argc, argv);
        } else if (command == "question-add") {
            if (argc != 8) {
                throw std::invalid_argument("question-add requires an offering, question, student, title and body");
            }
            const auto saved = store.askQuestion({argv[4], argv[3], argv[5], argv[6], argv[7],
                                                   beijingTimeNow(), std::nullopt});
            std::cout << "Saved\t" << saved.id << "\tpending\n";
        } else if (command == "question-answer") {
            if (argc != 6) {
                throw std::invalid_argument("question-answer requires a question, teacher and answer body");
            }
            const auto saved = store.answerQuestion(argv[3], {argv[4], argv[5], beijingTimeNow()});
            std::cout << "Saved\t" << saved.id << "\tanswered\t" << saved.answer->teacher_id << '\n';
        } else if (command == "tutoring-add") {
            if (argc < 10) {
                throw std::invalid_argument("tutoring-add requires an offering, ID, teacher, date, topic, summary and students");
            }
            const auto saved = store.addTutoring({{argv[4], argv[3], argv[5], {argv[6], argv[7], argv[8]}},
                                                    ds::SeqList<std::string>(argv + 9, argv + argc)});
            std::cout << "Saved\t" << saved.overview.id << '\t' << saved.student_ids.size() << '\n';
        } else if (command == "tutoring-edit") {
            if (argc < 9) {
                throw std::invalid_argument("tutoring-edit requires an ID, teacher, date, topic, summary and students");
            }
            const auto saved = store.editTutoring(argv[3], argv[4], {argv[5], argv[6], argv[7]},
                                                  ds::SeqList<std::string>(argv + 8, argv + argc));
            std::cout << "Saved\t" << saved.overview.id << '\t' << saved.student_ids.size() << '\n';
        } else if (command == "question" || command == "questions" || command == "student-questions" ||
                   command == "tutoring" || command == "student-tutoring") {
            runGuidanceRead(store, command, argc, argv);
        } else if (command == "evaluation-record") {
            if (argc != 7 && argc != 8) {
                throw std::invalid_argument("evaluation-record requires an offering, teacher, student, score and optional comment");
            }
            const auto score = teaching::parseTeacherEvaluationScore(argv[6]);
            const auto saved = store.recordTeacherEvaluation(
                {argv[3], argv[4], argv[5], score, argc == 8 ? argv[7] : "", beijingTimeNow()});
            std::cout << "Saved\t" << saved.offering_id << '\t' << saved.teacher_id
                      << '\t' << saved.student_id << '\t' << saved.score << '\n';
        } else if (command == "teacher-evaluation" || command == "evaluation-details" ||
                   command == "evaluation-rank" || command == "student-evaluations") {
            runEvaluationRead(store, command, argc, argv);
        } else if (command == "teachers-by-course" || command == "students-by-course") {
            printPeopleByCourse(store, command == "teachers-by-course", argc, argv);
        } else if (command == "notice-preview" || command == "notice-publish" || command == "notice-inbox" ||
                   command == "notice-open" || command == "notice-mail" || command == "notice-deliveries") {
            runNoticeCommand(store, command, argc, argv);
        } else if (!runAcademicWrite(store, command, argc, argv) &&
                   !runAcademicRead(store, command, argc, argv)) {
            runRead(store, command, argc, argv);
        }
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
