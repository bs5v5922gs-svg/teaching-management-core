#include "teaching/grade_book.hpp"

#include <stdexcept>
#include <string>

using namespace teaching;

namespace {

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)

template<class Exception, class Run>
void rejects(Run run) {
    try { run(); } catch (const Exception&) { return; }
    throw std::runtime_error("expected exception");
}

constexpr auto instant = "2026-12-01 08:00:00";
constexpr auto date = "2026-12-01";

Dataset sample() {
    Dataset data;
    data.teachers = {{"T", "教师"}, {"U", "另一教师"}};
    data.students = {{"S1","李明"}, {"S2","李明"}, {"S3","周同学"}};
    data.courses = {{"C1","程序设计", 300}, {"C2","算法", 200}, {"C3","数据库", 250}, {"C4","软件工程", 300}};
    data.offerings = {{"O1","C1","秋","A"}, {"O2","C1","秋","B"}, {"O3","C2","秋","A"}};
    data.assignments = {{"O1","T"},{"O1","U"},{"O2","T"},{"O3","T"}};
    data.enrollments = {{"O1","S1"},{"O1","S2"},{"O1","S3"},{"O2","S1"},{"O3","S1"}};
    data.profile_staff = {{"ADM","教务"}};
    data.notification_contacts = {{{RecipientRole::student,"S1"},"s1@example.invalid"}};
    data.prerequisites = {{"C1","C2",2},{"C2","C4",2},{"C3","C4",1}};
    data.course_outline = {{"C1","c","b","词法",1},{"C1","a","","概述",2},{"C1","b","a","基础",1}};
    return data;
}

void testExisting(GradeBook& book) {
    CHECK(book.search("李").students.size() == 2);
    CHECK(book.offeringsForTeacher("T").size() == 3 && book.teachersForOffering("O1").size() == 2);
    const auto set = [&](const char* offering, const char* student, const char* total) {
        return book.record(offering, student, "T", {{true, Score::parse("80")}, {true, Score::parse(total)}});
    };
    set("O1","S1","82"); set("O1","S2","0"); set("O2","S1","92"); set("O3","S1","78");
    CHECK(book.findTotal("O1", Score::parse("0")).size() == 1 && book.rank("O1")[2].student.id == "S3");
    CHECK(book.projectGpa("S1").hundredths == 360);
    CHECK(book.gpaRanking("O1")[0].rank == 1);
    book.addLesson({"L","O1","T",date,"顺序表"});
    book.recordAttendance({"L","S2",AttendanceStatus::late,"U"});
    CHECK(book.attendanceForStudent("S2")[0].attendance->status == AttendanceStatus::late);
    book.addHomework({"H","O1","T","习题","说明","2026-12-01 07:00"});
    book.submitHomework({"H","S1","text","答案",instant,std::nullopt,"",""});
    CHECK(isLate(book.homework("H"), *book.homeworkRoster("H")[0].submission));
    rejects<std::invalid_argument>([&] { book.reviewHomework("H","S1","U", Score::parse("81"), ""); });
    CHECK(book.reviewHomework("H","S1","T", Score::parse("81"), "").grade.regular == Score::parse("81"));
    book.addStudentRecord({"R","S1",StudentRecordKind::adverse,date,"违纪","记录","O1",RecordSeverity::severe,"ADM"});
    CHECK(book.studentRecords("S1").empty() && book.adverseRanking("ADM")[0].student.id == "S1");
    book.askQuestion({"Q1","O1","S1","题目","如何做",instant,std::nullopt});
    book.askQuestion({"Q2","O1","S2","题目","急问",instant,std::nullopt,true});
    CHECK(book.questionsForTeacher("O1","T",QuestionStatus::pending)[0].id == "Q2");
    book.answerQuestion("Q2",{"U","答复",instant});
    rejects<std::invalid_argument>([&] { book.answerQuestion("Q2",{"T","改答",instant}); });
    book.addTutoring({{"TU","O1","T",{date,"复习","纪要"}},{"S1","S2"}});
    book.editTutoring("TU","T",{date,"补充","纪要"},{"S1"});
    CHECK(book.tutoringForStudent("S2").empty());
    book.recordTeacherEvaluation({"O1","T","S1",90,"",instant});
    book.recordTeacherEvaluation({"O1","T","S1",100,"",instant});
    CHECK(book.evaluationRanking("ADM",{EvaluationScopeKind::offering,"O1"})[0].summary.average_hundredths == 10000);
    auto note = book.publishNotification({"N","ADM","单位","提醒","正文",instant,{"O1",NotificationAudience::both}});
    CHECK(note.deliveries.size() == 5 && note.batches.size() == 1 && note.batches[0].dequeued_count == 5);
    CHECK(book.openNotification("N",{RecipientRole::student,"S1"},instant).newly_read);
    CHECK(!book.openNotification("N",{RecipientRole::student,"S1"},instant).newly_read);
}

void testAdvanced(GradeBook& book) {
    CHECK(book.mergeOfferingGrades("O1","O2",true).rows[0].offering_id == "O2");
    CHECK(book.gradeRange("O1", Score::parse("0"), Score::parse("90")).rows.size() == 2);
    CHECK(book.studentTimeline("S1","ADM").size() == 1 && book.homeworkReviewChain("H").size() == 1);
    const auto roll = book.rollCall("O1", 1, 3, 2);
    CHECK(roll.size() == 3 && roll[0].id == "S2" && roll[0].id != roll[1].id && roll[0].id != roll[2].id);
    const auto matrix = book.gradeSparseMatrix();
    CHECK(matrix.matrix.triples().size() == 3 && matrix.matrix.triples()[0].value == 9200);
    const auto rotated = book.gradeSparseMatrix(true);
    CHECK(rotated.rows[0] == "C1" && rotated.num[0] == 2 && rotated.steps > 0);
    CHECK(book.huffmanGradeDecisionTree("O1").tree.stats().total_weight == 2);
    CHECK(book.courseOutline("C1").preorder[2] == "c");
    CHECK(book.courseOutline("C1").preorder == book.courseOutline("C1").iterative_preorder);
    const auto dependencies = book.courseDependencies("C2");
    CHECK(dependencies.prerequisites_dfs[0] == "C1" && dependencies.unlocks_bfs[0] == "C4");
    CHECK(book.curriculumTopologicalPlan().topology.acyclic());
    CHECK(book.curriculumCriticalPath().schedule.duration == 4);
    CHECK(book.shortestLearningPath(ds::SeqList<std::string>{}, "C4").credits_hundredths == 250);
    CHECK(book.shortestLearningPath("S1","C4").credits_hundredths == 0);
    rejects<PrerequisiteCycle>([&] { book.addPrerequisite({"C4","C1",1}); });
    CHECK(book.curriculumGraph().arcs().size() == 3);

    rejects<std::invalid_argument>([&] { book.setFormula({"O1","regular+","T",instant}); });
    rejects<std::invalid_argument>([&] { book.setFormula({"O1","missing","T",instant}); });
    rejects<std::invalid_argument>([&] { book.previewFormula("O1","T",{},"regular / 0"); });
    CHECK(book.previewFormula("O1","T",{},"1.005").rows[0].result == Score::parse("1.01"));
    book.setFormula({"O1","0.5*regular+0.5*exam","T",instant});
    ExamScores exams;
    exams.try_emplace("S1", Score::parse("98.55"));
    const auto formula = book.previewFormula("O1","T",exams);
    CHECK(formula.rows[0].result == Score::parse("89.78") && formula.rows[1].missing == "exam");
    auto applied = book.applyFormula("O1","T",exams);
    CHECK(applied.edits.size() == 1 && book.gradeForStudent("O1","S1")->total == Score::parse("89.78"));
    GradeHistory history(2);
    rejects<std::out_of_range>([&] { history.restore(false, [](auto&) {}); });
    history.remember(std::move(applied.edits));
    rejects<std::runtime_error>([&] { history.restore(false, [](auto&) { throw std::runtime_error("write error"); }); });
    CHECK(history.depth().undo_depth == 1);
    history.restore(false,[&](const auto& edits) { book.restoreGrades("O1","T",edits,false); });
    CHECK(book.gradeForStudent("O1","S1")->total == Score::parse("82") && history.depth().redo_depth == 1);
    history.restore(true,[&](const auto& edits) { book.restoreGrades("O1","T",edits,true); });
    CHECK(book.gradeForStudent("O1","S1")->total == Score::parse("89.78") && history.depth().remaining == 1);
    book.record("O1","S1","T",{{},{true,Score::parse("100")}});
    rejects<std::invalid_argument>([&] { history.restore(false,[&](const auto& edits) { book.restoreGrades("O1","T",edits,false); }); });
    CHECK(book.gradeForStudent("O1","S1")->total == Score::parse("100"));
}

}  // namespace

void testCore() {
    GradeBook book(sample());
    testExisting(book);
    testAdvanced(book);
}
