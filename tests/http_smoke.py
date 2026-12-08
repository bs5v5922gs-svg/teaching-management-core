"""Run curl against an isolated teaching_http process and a copy of the demo CSVs."""

import argparse
import contextlib
import json
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time
from urllib.parse import quote


ROOT = Path(__file__).resolve().parents[1]
TEACHER, STUDENT, ADMIN = "teacher:T001", "student:S001", "admin:ADM001"
OFFERING = "/offerings/CS101-2026A"


class Api:
    def __init__(self, base):
        self.base = base
        self.calls = 0

    def request(self, path, actor=TEACHER, body=None, expected=200, require_meta=False):
        command = ["curl", "--silent", "--show-error", "--noproxy", "*", "--max-time", "8",
                   "--write-out", "\n%{http_code}", "-H", f"X-Teaching-Actor: {actor}"]
        if body is not None:
            command += ["-H", "Content-Type: application/json", "--data", json.dumps(body)]
        raw = subprocess.check_output([*command, self.base + "/api" + path], text=True)
        payload, _, status = raw.rpartition("\n")
        assert int(status) == expected, (path, status, expected, payload[:500])
        data = json.loads(payload)
        if require_meta:
            assert {"structure", "algorithm", "time_complexity", "space_complexity", "metrics"} <= data["ds_meta"].keys(), path
        self.calls += 1
        return data


@contextlib.contextmanager
def run_server(binary, data):
    with socket.socket() as free:
        free.bind(("127.0.0.1", 0))
        port = free.getsockname()[1]
    process = subprocess.Popen([str(binary), str(data), str(port)], cwd=ROOT, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True)
    try:
        assert process.stdout.readline().startswith("Teaching workbench:"), process.stderr.read()
        yield Api(f"http://127.0.0.1:{port}")
    finally:
        if process.poll() is None:
            process.terminate()
        process.communicate(timeout=10)


def grades(api):
    call = api.request
    assert len(call("/offerings?teacher_id=T001")) >= 2
    assert call("/courses/CS101")["credits"] == 3
    assert len(call(OFFERING)["teachers"]) == 3
    assert call("/teachers/T001")["teacher_id"] == "T001"
    assert call("/students/S001")["student_id"] == "S001"
    assert call("/search?keyword=" + quote("李明"))["students"]
    assert len(call(OFFERING + "/roster")) == 70
    assert len(call(OFFERING + "/rank")) == 70
    assert [row["student_id"] for row in call(OFFERING + "/score-query?total=92.75")] == ["S003", "S004"]
    assert call("/students/S001/grades", STUDENT)[0]["total"] == 98.5
    call(OFFERING + "/roster", STUDENT, expected=403)
    call(OFFERING + "/grades", body={"student_id": "S007", "teacher_id": "T001", "total": 92.15})
    assert call("/grades/history?offering_id=CS101-2026A", require_meta=True)["undo_depth"] == 1
    selector = {"offering_id": "CS101-2026A"}
    call("/grades/undo", body=selector, require_meta=True)
    assert not call(OFFERING + "/score-query?total=92.15")
    call("/grades/undo", body=selector, expected=409)
    call("/grades/redo", body=selector, require_meta=True)
    assert call(OFFERING + "/score-query?total=92.15")[0]["student_id"] == "S007"
    interval = call(OFFERING + "/grade-range?low=92.00&high=93.00", require_meta=True)
    assert [row["student_id"] for row in interval["rows"]] == ["S007", "S003", "S004"]
    merged = call("/offerings/merge?offering_a=CS101-2026A&offering_b=CS101-2026B&order=total", require_meta=True)
    assert len(merged["rows"]) > 70
    roll = call(OFFERING + "/roll-call?offset=2&step=2&count=7", require_meta=True)
    assert len({row["student_id"] for row in roll["students"]}) == 7
    tiers = call("/analytics/huffman-tiers?offering_id=CS101-2026A", require_meta=True)
    assert len(tiers["nodes"]) == 2 * len(tiers["tiers"]) - 1
    path = OFFERING + "/formula"
    assert "exam" in call(path, require_meta=True)["expression"]
    call(path, body={"expression": "regular /"}, expected=422)
    expression = "(regular + exam) / 2"
    call(path, body={"expression": expression}, require_meta=True)
    preview = call(path + "/preview", body={"exam_scores": {"S001": "90.50"}}, require_meta=True)
    assert preview["postfix"] == ["regular", "exam", "+", "2", "/"]
    assert preview["rows"][0]["total"] == 92.75
    call(path + "/preview", body={"expression": "1 / 0"}, expected=422)
    call(path + "/apply", body={"expected_expression": "exam", "exam_scores": {"S001": 90.50}}, expected=409)
    applied = call(path + "/apply", body={"expected_expression": expression, "exam_scores": {"S001": 90.50}}, require_meta=True)
    assert applied["updated_count"] == 1
    assert call("/students/S001/grades", STUDENT)[0]["total"] == 92.75
    call("/grades/undo", body=selector, require_meta=True)
    assert call("/students/S001/grades", STUDENT)[0]["total"] == 98.5
    call("/grades/redo", body=selector, require_meta=True)
    return path


def curriculum_and_matrix(api):
    call = api.request
    graph = call("/curriculum/graph", ADMIN, require_meta=True)
    assert len(graph["order"]) == 8
    dependencies = call("/curriculum/dependencies?course_id=CS301", require_meta=True)
    assert set(dependencies["prerequisites_dfs"]) == {"CS001", "CS101", "CS102"}
    schedule = call("/curriculum/critical-path", require_meta=True)
    assert schedule["minimum_terms"] == 5 and schedule["path"][0] == "CS001"
    route = call("/curriculum/learning-path?student_id=S001&target_course_id=CS303", ADMIN, require_meta=True)
    assert route["path"][-1] == "CS303" and route["credits"] >= 0
    call("/curriculum/prerequisites", ADMIN, {"prereq_course_id": "CS102", "course_id": "CS302"}, require_meta=True)
    cycle = call("/curriculum/prerequisites", ADMIN, {"prereq_course_id": "CS303", "course_id": "CS001"}, expected=400, require_meta=True)
    assert "CS001" in cycle["cycle_courses"] and "CS102" not in cycle["cycle_courses"]
    call("/curriculum/prerequisites", TEACHER, {"prereq_course_id": "CS303", "course_id": "CS001"}, expected=403)
    outline = call("/courses/CS101/outline", require_meta=True)
    assert outline["preorder"] == outline["iterative_preorder"] and outline["postorder"] == outline["iterative_postorder"]
    normal = call("/analytics/grade-matrix?transpose=0", ADMIN, require_meta=True)
    transpose = call("/analytics/grade-matrix?transpose=1", ADMIN, require_meta=True)
    assert transpose["rows"] == normal["columns"] and transpose["columns"] == normal["rows"]
    assert sum(transpose["num"]) == len(normal["triples"])
    assert {(a["col"], a["row"], a["value"]) for a in normal["triples"]} == {
        (a["row"], a["col"], a["value"]) for a in transpose["triples"]
    }
    call("/analytics/grade-matrix?transpose=1", STUDENT, expected=403)


def teaching_operations(api):
    call = api.request
    assert call(OFFERING + "/lessons")
    call(OFFERING + "/lessons", body={"lesson_id": "L-SMOKE", "teacher_id": "T001", "date": "2026-12-01", "topic": "链表"})
    call("/attendance", body={"lesson_id": "L-SMOKE", "student_id": "S001", "teacher_id": "T001", "status": "present"})
    assert len(call("/lessons/L-SMOKE/attendance")) == 70
    assert any(row["lesson_id"] == "L-SMOKE" for row in call("/students/S001/attendance", STUDENT))
    assert call(OFFERING + "/homeworks")
    call(OFFERING + "/homeworks", body={"homework_id": "HW-SMOKE", "teacher_id": "T001", "title": "练习",
                                      "description": "实现归并", "due_at": "2099-12-01 20:00"})
    for student in ("S001", "S002"):
        call("/homeworks/HW-SMOKE/submit", "student:" + student, {"student_id": student, "kind": "text", "content": "答案"})
    assert len(call("/homeworks/HW-SMOKE/submissions")) == 2
    chain = call("/homeworks/HW-SMOKE/review-chain", require_meta=True)["rows"]
    assert chain[0]["next_student_id"] == "S002" and chain[1]["previous_student_id"] == "S001"
    call("/homeworks/HW-SMOKE/review", body={"student_id": "S001", "teacher_id": "T001", "score": 93, "feedback": ""})
    assert call("/students/S001/homeworks", STUDENT)
    call("/profile-records", ADMIN, {"staff_id": "ADM001", "record_id": "PROFILE-SMOKE", "student_id": "S001",
                                   "date": "2026-12-01", "kind": "award", "title": "实践", "description": "通过"})
    assert any(row["record_id"] == "PROFILE-SMOKE" for row in call("/students/S001/profile", STUDENT)["records"])
    assert len(call("/gpa-rank?offering_id=CS101-2026A", ADMIN)) == 70
    assert len(call("/adverse-rank?staff_id=ADM001&offering_id=CS101-2026A", ADMIN)) == 70
    question = call("/questions", STUDENT, {"student_id": "S001", "offering_id": "CS101-2026A", "title": "作业",
                                            "body": "需要答疑", "urgent": True}, require_meta=True)
    assert call("/questions?offering_id=CS101-2026A&teacher_id=T001&status=pending")[0]["question_id"] == question["question_id"]
    assert call("/questions?offering_id=CS101-2026A&student_id=S001", STUDENT)
    call("/questions/" + question["question_id"] + "/answer", body={"teacher_id": "T001", "body": "已答复"})
    call("/tutoring?offering_id=CS101-2026A", body={"teacher_id": "T001", "tutoring_id": "TU-SMOKE",
        "date": "2026-12-01", "topic": "作业", "summary": "讲解", "student_ids": ["S001", "S002"]})
    assert call("/tutoring?offering_id=CS101-2026A&teacher_id=T001")
    assert call("/tutoring?offering_id=CS101-2026A&student_id=S001", STUDENT)
    assert call("/evaluations?student_id=S001&offering_id=CS101-2026A", STUDENT)
    call("/evaluations", STUDENT, {"offering_id": "CS101-2026A", "student_id": "S001", "teacher_id": "T001", "score": 96})
    assert call("/evaluations/rank?staff_id=ADM001&scope_kind=offering&scope_id=CS101-2026A", ADMIN)


def notifications(api):
    call = api.request
    target = {"offering_id": "CS101-2026A", "staff_id": "ADM001", "audience": "both"}
    preview = call("/notifications/preview", ADMIN, target)
    assert (preview["teacher_count"], preview["student_count"]) == (3, 70)
    notice = call("/notifications/publish", ADMIN, {**target, "unit": "教务处", "title": "课务消息", "body": "测试"}, require_meta=True)
    assert [row["dequeued_count"] for row in notice["batches"]] == [16, 16, 16, 16, 9]
    assert call("/notifications?staff_id=ADM001", ADMIN)
    note_id = notice["notification_id"]
    assert call(f"/notifications/{note_id}/batches?staff_id=ADM001", ADMIN, require_meta=True)["batches"] == notice["batches"]
    assert len(call(f"/notifications/{note_id}/deliveries?staff_id=ADM001", ADMIN)) == 73
    assert call("/notifications/inbox?role=student&person_id=S001&status=unread", STUDENT)
    read = call(f"/notifications/{note_id}/open", STUDENT, {"role": "student", "person_id": "S001"})
    assert read["read_at"]
    return note_id


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--browser-script", type=Path)
    args = parser.parse_args()
    binary = args.binary.resolve()
    with tempfile.TemporaryDirectory(prefix="teaching-http-smoke-") as workdir:
        data = Path(workdir) / "extended"
        legacy = Path(workdir) / "legacy"
        shutil.copytree(ROOT / "data/demo", data)
        shutil.copytree(data, legacy)
        for file in ("prerequisites.csv", "grade_formulas.csv", "course_outline.csv"):
            (legacy / file).unlink()
        with run_server(binary, legacy) as api:
            assert len(api.request(OFFERING + "/roster")) == 70
            assert api.request(OFFERING + "/formula", require_meta=True)["expression"] is None
            assert api.request("/courses/CS101/outline", require_meta=True)["nodes"] == []
            assert api.request("/curriculum/graph", require_meta=True)["edges"] == []
            print(f"Legacy CSV without optional files: {api.calls} HTTP checks passed.", flush=True)
        with run_server(binary, data) as api:
            formula_path = grades(api)
            curriculum_and_matrix(api)
            teaching_operations(api)
            notice = notifications(api)
            print(f"Extended data: {api.calls} curl API checks passed.", flush=True)
            if args.browser_script:
                subprocess.run(["node", str(args.browser_script.resolve()), api.base], check=True, timeout=100)
        with run_server(binary, data) as api:
            assert api.request(formula_path)["expression"]
            assert api.request("/grades/history?offering_id=CS101-2026A")["undo_depth"] == 0
            assert api.request(f"/notifications/{notice}/batches?staff_id=ADM001", ADMIN)["batches"]
            assert api.request("/questions?offering_id=CS101-2026A&student_id=S001", STUDENT)[0]["urgent"]
            print(f"Restart persistence and session-local history: {api.calls} curl checks passed.", flush=True)


if __name__ == "__main__":
    main()
