#pragma once

#include "teaching/grade_book.hpp"

#include <filesystem>
#include <utility>

namespace teaching {

// 负责读写指定目录下的 CSV 文件，业务校验由 GradeBook 完成。
class CsvStore {
public:
    explicit CsvStore(std::filesystem::path directory) : directory_(std::move(directory)) {}

    // 加载基础数据与教学记录，必要时恢复未完成的批改写入。
    GradeBook load() const;
    // 写入操作在文件锁内读取并保存，保存完成后返回更新结果。
    Grade record(const std::string& offering_id, const std::string& student_id,
                 const std::string& teacher_id, const GradeChanges& changes) const;
    GradeRevision recordWithRevision(const std::string& offering_id, const std::string& student_id,
                                     const std::string& teacher_id, const GradeChanges& changes) const;
    GradeFormula setFormula(GradeFormula formula) const;
    FormulaApplication applyFormula(const std::string& offering_id, const std::string& teacher_id,
                                    const ExamScores& exams = {},
                                    const std::optional<std::string>& expected_expression = std::nullopt) const;
    void restoreGrades(const std::string& offering_id, const std::string& teacher_id, const GradeBatch& edits, bool redo) const;
    CoursePrerequisite addPrerequisite(CoursePrerequisite prerequisite) const;
    Lesson addLesson(Lesson lesson) const;
    Attendance recordAttendance(Attendance attendance) const;
    Homework addHomework(Homework homework) const;
    HomeworkSubmission submitHomework(HomeworkSubmission submission) const;
    HomeworkReview reviewHomework(const std::string& homework_id, const std::string& student_id,
                                  const std::string& teacher_id, Score score, std::string feedback) const;
    StudentRecord addStudentRecord(StudentRecord record) const;
    Question askQuestion(Question question) const;
    Question answerQuestion(const std::string& question_id, QuestionAnswer answer) const;
    TutoringSession addTutoring(TutoringSession session) const;
    TutoringSession editTutoring(const std::string& id, const std::string& teacher_id,
                                 TutoringDetails details, ds::SeqList<std::string> student_ids) const;
    TeacherEvaluation recordTeacherEvaluation(TeacherEvaluation evaluation) const;
    Notification publishNotification(NotificationMessage message) const;
    NotificationReceipt openNotification(const std::string& id, const NotificationRecipient& recipient,
                                         std::string read_at) const;

private:
    std::filesystem::path directory_;
};

}  // namespace teaching
