# 智慧教学管理系统

系统按开课实例管理成绩、授课、考勤、作业、答疑、辅导和评教，并提供学生档案、项目绩点和教学活动通知。课程可以在不同学期或教学班重复开设，每个开课实例分别维护任课教师、选课学生和教学记录。

## 浏览器工作台

从 GitHub 克隆项目。

```sh
git clone https://github.com/bs5v5922gs-svg/teaching-management-core.git
cd teaching-management-core
```

已有本地仓库时，在 `main` 分支执行 `git pull --ff-only origin main`。

准备好 C++17 编译器和 CMake 3.16 或更新版本。在 macOS 或 Linux 终端从项目根目录构建 HTTP 服务。Windows 可使用 WSL 中的 Linux 环境。首次构建 HTTP 目标需要联网下载并核验固定版本的 HTTP 和 JSON 依赖。

```sh
cmake -S . -B build/http -DTEACHING_BUILD_HTTP=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/http --parallel
mkdir -p build/web-demo-data
cp -n data/demo/*.csv build/web-demo-data/
./build/http/teaching_http build/web-demo-data
```

保持服务运行，在本机浏览器打开 [教学工作台](http://localhost:8080/)，从顶部切换教师、学生或教务角色。各业务模块通过同源 `/api` 读写 `build/web-demo-data` 中的 CSV，重新启动后可继续读取此前保存的记录。按 `Ctrl+C` 停止服务。如果端口被占用，可运行 `./build/http/teaching_http build/web-demo-data 8081`，再打开 [备用端口](http://localhost:8081/)。

服务只监听 `127.0.0.1`。角色切换用于本机演示，通过 `X-Teaching-Actor` 请求头传递身份，例如 `teacher:T001`。服务核验业务范围和人员编号；角色模拟不提供登录认证。

成绩页支持配置公式、试算与批量应用，期末分每行按 `S001=90.50` 输入。缺少引用变量的学生会标明原因，应用时跳过这些记录。手工登分和公式批量应用可在当前服务进程内按教师、开课撤销与重做。服务重启后保留写回的成绩。

「培养方案与先修图」可查看前置课程、后续课程和先修网络的最短周期。补修路径按未通过的前置课程学分计算，结果同时列出该目标课程的全部未完成先修课。「课程大纲与成绩矩阵」提供大纲遍历和成绩矩阵转置。矩阵对重复修读取最高总评，已录入的 0 分仍占一个三元组。

## 编译

使用 C++17 编译器和 CMake 3.16 或更新版本。CSV 存储适配器使用 POSIX 文件锁，当前面向 macOS 和 Linux。

```sh
cmake -S . -B build
cmake --build build
```

也可以直接用编译器构建。

```sh
mkdir -p build
c++ -std=c++17 -O2 -Iinclude src/grade_book.cpp src/academic_tools.cpp src/csv_store.cpp src/main.cpp -o build/teaching
```

## 演示

演示班 `CS101-2026A` 有 3 名教师和 70 名学生。同一课程还有 B 班，可用来验证两个开课实例的成绩和录入权限各自独立。

```sh
demo=$(mktemp -d)
cp data/demo/*.csv "$demo/"

./build/teaching "$demo" offering CS101-2026A
./build/teaching "$demo" teacher T002
./build/teaching "$demo" student S001
./build/teaching "$demo" search 李明
./build/teaching "$demo" search 数据结构
./build/teaching "$demo" score CS101-2026A 92.75
./build/teaching "$demo" rank CS101-2026A

./build/teaching "$demo" record CS101-2026A S007 T002 --regular 88 --total 93.25
./build/teaching "$demo" student S007
```

每名学生在每个开课实例中有一份成绩，并记录最近更新的教师工号。两个成绩字段各自支持 0 至 100 分、最多两位小数。任课教师可录入总评和还未由作业计算的平时分。录入时可省略某个字段以保留其值，也可用 `-` 清空允许手工录入的字段。成绩榜按总评分降序排列，同分按学号，未录入排在 0 分之后。

### 授课与考勤

沿用上面复制好的演示数据目录。

```sh
./build/teaching "$demo" lessons CS101-2026A
./build/teaching "$demo" lesson-add CS101-2026A A-L03 T001 2026-11-23 "树的遍历"
./build/teaching "$demo" attendance-record A-L03 S001 T001 present
./build/teaching "$demo" attendance-record A-L03 S002 T002 late
./build/teaching "$demo" attendance A-L03
./build/teaching "$demo" student-attendance S002
```

- 任课教师创建课次时填写唯一课次编号、授课日期与主题。同一教学班可在同一天有多个课次。
- 任课教师可以登记或更正本班学生的考勤。每个课次、每名学生只保留一条记录和最后登记的教师工号。
- 支持 `present` 出勤、`late` 迟到、`absent` 缺席和 `excused` 请假。查询用 `unrecorded` 表示尚未登记。
- 按课次查询会显示全体选课学生及状态汇总。按学号查询会按日期显示学生当前选课班级的课次和考勤。

### 作业与批改

沿用上面复制好的演示数据目录。演示作业 `A-H01` 已包含按时和迟交的提交。

```sh
./build/teaching "$demo" homeworks CS101-2026A
./build/teaching "$demo" homework A-H01
./build/teaching "$demo" homework-add CS101-2026A A-H03 T001 "2026-12-15 20:00" "树的遍历" "实现前序遍历"
./build/teaching "$demo" homework-submit A-H03 S001 --file-ref "submissions/trees.cpp"
./build/teaching "$demo" homework-submit A-H03 S001 --text "先访问根节点，再遍历左右子树"
./build/teaching "$demo" homework-review A-H03 S001 T001 92.75 "补充空树测试"
./build/teaching "$demo" homework-review A-H01 S001 T001 89.50 "请注明时间复杂度"
./build/teaching "$demo" student-homework S001
./build/teaching "$demo" student S001
```

- 任课教师布置作业。已选课学生可用学号提交文本或文件路径引用。系统保存引用字符串，文件由提交者管理。
- 截止时间和提交时间均使用北京时间。若截止时间为 `20:00`，从 `20:00:01` 起标记迟交，迟交仍可批改。
- 批改前可重交，保存最新提交。批改后由布置者更正分数和评语。查询显示未提交、待批改或已批改，以及提交的时间和迟交状态。
- 首次批改后，平时分由该生在本教学班已批改作业的等权平均决定，四舍五入到两位小数。上例中 `92.75` 和 `89.50` 得到 `91.13`。总评可单独录入。

### 学生档案与排序

沿用上面复制好的演示数据目录。普通档案查询显示获奖、竞赛、学术交流和项目绩点。录入档案、查看不良记录及其榜单时，命令行会核对 `profile_staff.csv` 中的工号。数据目录的文件访问由操作系统权限管理。

```sh
./build/teaching "$demo" student-profile S001
./build/teaching "$demo" student-profile S004 --staff ADM001
./build/teaching "$demo" profile-add ADM001 P007 S002 award 2026-11-23 "优秀项目奖" "课程项目展示获奖"
./build/teaching "$demo" profile-add ADM001 P008 S004 adverse 2026-11-23 "课堂记录" "演示一般等级" --offering CS101-2026A --severity moderate
./build/teaching "$demo" gpa-rank
./build/teaching "$demo" gpa-rank CS101-2026A
./build/teaching "$demo" adverse-rank ADM001 CS101-2026A
```

- 档案按学号保存，列表按日期从新到旧排列。关联教学班时校验选课关系。不良记录需要填写 `mild` 轻微、`moderate` 一般或 `severe` 严重，也会保存录入工号。
- 项目绩点采用上海大学公开本科手册的百分制换算档位，例如 85 至低于 90 分对应 3.7。项目规则对同一课程取最高总评并计一次学分，再按学分加权，四舍五入到两位小数。演示学生 `S001` 的两门课程分别为 3 学分、4.0 绩点和 2 学分、3.0 绩点，项目绩点为 3.60。 [上海大学本科生学生手册，第十七条](https://xxgk.shu.edu.cn/ziliao/shanghaidaxuexuebenkeshengxueshengshouce2023nian.pdf#page=46)
- 在 `courses.csv` 的 `credits` 列填写正数，最多两位小数。总评为 0 分的课程参与加权。学生无总评或参与计算的课程缺学分时，在绩点榜末尾单列原因。
- 绩点相同的学生并列，组内按学号排列。严重程度榜依次按最高等级、不良记录总数降序，再按学号升序。教学班筛选限定候选学生，计算使用每名学生的完整记录。

### 答疑与辅导

沿用上面复制好的演示数据目录。学生和教师命令按传入的学号或工号核对身份关系，数据目录的文件访问由操作系统权限管理。

```sh
./build/teaching "$demo" question-add CS101-2026A A-Q03 S001 "递归终止条件" "前序遍历何时返回？"
./build/teaching "$demo" questions CS101-2026A T002 pending
./build/teaching "$demo" question-answer A-Q03 T002 "遇到空节点就返回。"
./build/teaching "$demo" question A-Q03 --student S001
./build/teaching "$demo" student-questions S001

./build/teaching "$demo" tutoring-add CS101-2026A A-TU03 T001 2026-11-23 "树的遍历" "练习递归和迭代写法" S001 S002
./build/teaching "$demo" tutoring-edit A-TU03 T001 2026-11-23 "树的遍历" "补充边界条件" S001 S003
./build/teaching "$demo" tutoring CS101-2026A T003
./build/teaching "$demo" student-tutoring S001
```

- 学生提交后保存原题和北京时间。提问学生与本班任课教师可查看，教师可按 `pending` 待答复或 `answered` 已答复筛选。
- 本班任课教师均可首次答复。首位答复教师可再次调用 `question-answer` 更正，保存最新答复和更新时间。
- 辅导登记至少需要一名参与学生，名单不得重复，并校验每人均已选课。原登记教师可更正日期、主题、小结和整份名单。
- 本班任课教师可查看完整名单，学生视图只显示本人参与的辅导及其日期、主题、辅导教师和小结。

### 教师评教与课程名单

沿用上面复制好的演示数据目录。命令根据传入的学号、教师工号和教务授权名单核验操作权限。

```sh
./build/teaching "$demo" student-evaluations S001
./build/teaching "$demo" teacher-evaluation T001 --course CS101
./build/teaching "$demo" evaluation-details ADM001 --offering CS101-2026A
./build/teaching "$demo" evaluation-rank ADM001 --offering CS101-2026A
./build/teaching "$demo" evaluation-rank ADM001 --course CS101
./build/teaching "$demo" evaluation-record CS101-2026A T001 S001 80 "希望增加习题讲解"
./build/teaching "$demo" teachers-by-course CS101
./build/teaching "$demo" students-by-course
```

- 已选课学生可对本班每位任课教师给出 1 至 100 分的整数评分，可选填评语。重复提交按开课编号、教师工号和学号更新原记录，保存北京时间。旧 5 分制 CSV 读取时乘以 20，首次更新时原子保存为带有 `score_scale=100` 的格式。
- 学生查询自己提交的评价，教师查询本人平均分及评价数。教务使用授权工号查询明细和排名。
- 课程汇总时每条评价等权。演示教师 `T001` 在 `CS101` 的两个班的旧记录换算为 100、80、40 分，更新前课程平均分为 `73.33`。有一条评价即可入榜，平均分保留两位小数，同分并列且组内按工号升序。无评价教师在榜尾单列。
- 课程名单按课程编号、开课编号、人员编号升序输出，保留不同教学班中的人员记录。可选传入课程编号做筛选。

### 教学活动通知

沿用上面复制好的演示数据目录。教务工号来自 `profile_staff.csv`，模拟邮箱来自 `notification_contacts.csv`。示例地址使用 `example.invalid`。

```sh
./build/teaching "$demo" notice-preview ADM001 --offering CS101-2026A both
./build/teaching "$demo" notice-publish ADM001 N001 "计算机学院" "项目演示安排" "请于周五带上项目源码和演示数据。" --offering CS101-2026A both
./build/teaching "$demo" notice-inbox student S001 unread
./build/teaching "$demo" notice-mail N001 student S001
./build/teaching "$demo" notice-mail N001 student S002
./build/teaching "$demo" notice-open N001 student S001
./build/teaching "$demo" notice-inbox student S001 read
./build/teaching "$demo" notice-deliveries ADM001 N001
```

- 通知范围支持 `--all` 全体或 `--offering` 指定教学班；对象支持 `teachers` 教师、`students` 学生或 `both`。预览展示人数及缺邮箱人数。
- 正式发布时一次保存通知、收件名单和邮箱快照。演示班有 3 名教师和 70 名学生，发布给两类人员时共生成 73 条站内记录。邮箱存在时标记为 `simulated`，缺失时标记为 `skipped` 并说明 `missing-email`。递送记录用于模拟验收。
- 收件人按角色和编号查询个人收件箱及模拟邮件预览。打开站内正文会记下第一次阅读的北京时间，列表显示站内已读状态，邮件预览显示模拟递送结果。
- 教务可核对每位收件人的递送和已读状态。通知编号唯一，发布更正时使用新编号。

## 数据与接口

| CSV 文件 | 字段 |
|---|---|
| `teachers.csv` | `teacher_id,name` |
| `students.csv` | `student_id,name` |
| `courses.csv` | `course_id,name,credits`，兼容旧表头 `course_id,name` |
| `offerings.csv` | `offering_id,course_id,term,section` |
| `assignments.csv` | `offering_id,teacher_id` |
| `enrollments.csv` | `offering_id,student_id` |
| `grades.csv` | `offering_id,student_id,regular,total,recorded_by` |
| `lessons.csv` | `lesson_id,offering_id,teacher_id,date,topic` |
| `attendance.csv` | `lesson_id,student_id,status,recorded_by` |
| `homeworks.csv` | `homework_id,offering_id,teacher_id,title,description,due_at` |
| `homework_submissions.csv` | `homework_id,student_id,kind,content,submitted_at,score,feedback,reviewed_by` |
| `profile_staff.csv` | `staff_id,name` |
| `student_records.csv` | `record_id,student_id,kind,date,title,description,offering_id,severity,recorded_by` |
| `questions.csv` | `question_id,offering_id,student_id,title,body,submitted_at,answer_teacher_id,answer_body,answer_updated_at,urgent`，旧版可省略末列 |
| `prerequisites.csv` | 可选，`prereq_course_id,course_id,duration_terms` |
| `grade_formulas.csv` | 可选，`offering_id,expression,updated_by,updated_at` |
| `course_outline.csv` | 可选，`course_id,node_id,parent_id,title,hours` |
| `tutoring.csv` | `tutoring_id,offering_id,teacher_id,date,topic,summary,student_id` |
| `teacher_evaluations.csv` | `offering_id,teacher_id,student_id,score,comment,updated_at,score_scale`，兼容无 `score_scale` 列的旧 5 分制表 |
| `notification_contacts.csv` | `role,person_id,email` |
| `notifications.csv` | `notification_id,publisher_id,publishing_unit,title,body,published_at,offering_id,audience,recipient_role,recipient_id,email,read_at` |

CSV 使用 UTF-8，第一行为表头。空分数用空字段表示。加载时校验唯一编号及表间关联。旧版数据目录可省略课次、考勤、作业、提交、教务授权、学生档案、答疑、辅导、评教、通知及联系表。可录入的记录表在首次写入时创建。

所有写入共用文件锁，待临时文件写完再替换原文件。批改先写入恢复日志，再更新提交表和成绩表。若进程在两次替换之间退出，下次查询或写入会在同一把锁内校验并重放日志，完成后删除日志。

待答复问题的三个答复字段为空。小组辅导在 `tutoring.csv` 中按参与人展开为多行，加载时按辅导编号合并，更正时一次替换文件以保存整份名单。

`notifications.csv` 按收件人展开为多行，空 `offering_id` 表示全体，空 `email` 表示模拟邮件跳过，空 `read_at` 表示未读。同一编号的多行共享通知正文，发布和首次已读都使用文件锁与原子替换。

- `teaching_core` 提供 `GradeBook`，承载教学记录的数据校验、录入、查询和排序。后续 GUI 可调用这套接口。
- `teaching_csv` 提供 `CsvStore`，负责导入和持久化。
- 编号定位使用手写二分查找。姓名与课程名搜索使用手写 KMP 子串匹配，区分大小写。
- 指定开课实例的总评精确查询逐项比较，分数在核心中按整数百分位存储。成绩榜使用手写稳定归并排序，排序阶段的时间复杂度为 O(n log n)。

## 进阶命令与测试

```sh
./build/teaching "$demo" topo-sort
./build/teaching "$demo" critical-path
./build/teaching "$demo" learning-path S001 CS303
./build/teaching "$demo" grade-range CS101-2026A 80 90
./build/teaching "$demo" formula-preview CS101-2026A T001 S001=90.50
./build/teaching "$demo" grade-matrix --transpose
./build/teaching "$demo" course-outline CS101 --iterative
./build/teaching --help
```

新增 HTTP 查询和写入响应的 `ds_meta` 描述结构、算法、复杂度和当前运行计数。哈夫曼诊断比较档位频度加权后的树深与顺序阈值判断次数。项目绩点仍按上海大学的分数阈值判档。通知详情的循环队列轨迹根据发布时固化的收件名单重建。

```sh
cmake -S . -B build/ds-asan -DTEACHING_BUILD_HTTP=OFF -DTEACHING_SANITIZERS=ON
cmake --build build/ds-asan --parallel
ctest --test-dir build/ds-asan --output-on-failure

cmake -S . -B build/http -DTEACHING_BUILD_HTTP=ON
cmake --build build/http --parallel
python3 tests/http_smoke.py build/http/teaching_http
```
