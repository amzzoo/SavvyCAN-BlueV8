# BlueV8 会话接续

## 最新交接（2026-11-06T19:26:49.205534+08:00）

U-LICENSE-004，Codex/会话ID、Context占用率UNKNOWN。任务为本地许可/来源与511候选实际审查，明确私有源码归档和公开/二进制发行不同，最小补声明并提出commit顺序。遵循共享锁，原始快照/恢复副本在backup-runtime/license-review-004/；归档核验后仅释放本会话锁。本轮不push/改写/覆盖/启用备份，不改生产或原测试，不重复网络、Git完整性或D1测试。

## 已完成结论

输入tree65bc6a81f71e88f7794a37b2eefa9ef97086fb52共511文件，逐项blob/SHA-256/大小/许可/来源/引入commit/建议均在[THIRD_PARTY_FILE_REVIEW.json](../IP_Evidence/THIRD_PARTY_FILE_REVIEW.json)：407上游原样、8D1/.gitignore增量、95BlueV8材料、1origin。无cache/temp/SDK路径或秘密规则命中，无>5MiB文件；最大qcustomplot.cpp约1.31MB是必要源码。

QCP明确来自上游Wireshark副本，公开GPL源码许可可用于私人保留，不臆造商业/专属授权。QMQTT官方也同时有EPL/EDL顶层及BSD式头，属上游既有结构，两个无头WebSocket cpp在官方同样如此；保留全套声明。Qt复制为上游CommFrame既有行为，比较官方Qt5.15.2/6.9.0，补包级版权/开放许可说明，不猜最初版本、不改生产头。另识别JSEdit的Ariya Hidayat BSD式许可。

新增四个LICENSES文件：GPL2、GPL3、LGPL3（与官方Qt v6.9.0文本blob完全匹配）和Qt-QCanBusFrame-NOTICE；根MIT、原BSD/EPL/EDL及源码头均原样保留。根notice补Noun原README六作者、图ID/CCBY3链接及上游修改说明。新增逐文件JSON，修订既有组件报告/来源/决策/研究索引/状态交接和Git证据。没有删除/替换未知来源素材，原ZIP/源码恢复副本/临时pack保留。

**限定结论**：没有发现本次私人源码/研发证据归档的确定禁止项，按条款和署名保留后可以准备本地commit；不再把所有发行许可缺口笼统阻止私人归档。这不是private豁免第三方权利，不是全部作者/权利链/公开或二进制发行审查通过。

## 保留的问题与准确路径

- can_structs.h：精确Qt复制版本UNKNOWN，Qt部分由补充notice说明，不能把MIT或比较版本当作确切来源证明。
- images/sourceImages/的6组PNG/XCF及9个Noun衍生图共21路径：README与通用CCBY有依据，但具体历史单项页面/取得日期、三个signal-ID对应作者未独立确认；全部现有作者/原图保留，不能宣称付费免署名或逐项授权书已取得。
- images/{NavBack,NavForward,PauseHS,PlayHS,ReverseHS,StopHS,move_up,move_down}.png共8路径：原画师/外部图标包来源UNKNOWN，按上游源码包与根许可范围判断私有保留；未来公开/重打包前查提交者或权利人。其余logo/截图/例库不声称获得制造商/商标背书。
- 三个unit_tests/test_obd2_{pids,poller,window}.cpp含上游VIN样式测试常量；属于测试输入，不是用户新实车采集，不宣称必为虚构或已匿名化。两个CHATGPT_HISTORY_ACCESS报告含目标聊天URL/ID，当前仅私人证据，不含认证秘密/正文；公开副本以后另行脱敏，原件不改。

准确全路径/引入commit/许可依据及措施见组件报告与JSON。GPL文本来自官方Qt仓库，GNU网页/若干图标单项页访问失败如实记录，不把搜索摘录当完整原件。源码/原测试保持，后续PCAN SDK/二进制链接/安装包仍另审。

## 当前Git与最终方案

开发HEAD仍无提交main，真实index不存在；recovery/bluev8-20261106仅指向原origin fd9fe5714c49c40b23f608389eb21a579dffc640；upstream固定b085b6f6379f69052a66c6e2d2db6f6cd46af249完整1946祖先与origin独立根1的已验证关系不变。本轮不重新fetch/fsck或重跑10330对象测试。

旧tree003保持，新四许可文件+一审查JSON使候选共516（515工作文件+origin“试试看”27字节）。[candidate-tree.json](backup-runtime/license-review-004/candidate-tree.json)在文档冻结后提供最终tree、逐文件SHA/大小、M0/C1–C4各阶段tree及明确路径组；由refs/bluev8/review/tree-004固定，旧review ref不改。tree/计划不是commit，没有实际候选commit SHA/线传量。

拟提交顺序：M0 parents=[origin fd9fe571,upstream b085b6f]使用416文件union tree a847ba9e642ff50f1950b05028bde780d82125ce；C1 parent=M0归档D1十四路径；C2 parent=C1归档31历史证据；C3 parent=C2治理/许可42路径；C4 parent=C3 Git/备份21路径。后续真实commit须用真实日期/批准身份、说明Codex参与，并与冻结tree/路径逐项核对。用户本轮要求方案，本轮未创建commit。

## 下一步与禁止事项

从根AGENTS → PROJECT_STATUS → 本交接，再看组件报告/逐文件JSON和GIT_BACKUP_PLAN最新004节。原恢复报告latest_session_id=U-LICENSE-004，前序“OPEN则一概不能归档”保留为历史，当前仅私人源码归档判定收窄；旧网络失败也不是当前问题。

如果用户继续授权实际commit，先核对真实改动与锁，按隔离分支/临时index和M0/C1–C4组生成并审查真实commit、精确tree/可达内容及预期origin/main未变化，再报告并单独取得首次单ref push确认。不要重跑已通过网络/对象/D1检查，不重初始化、不移动开发HEAD/真实index或覆盖工作文件。首次push成功后备份白名单/启用launchd仍另行审查/确认；旧GIT_BACKUP_AUDIT不能当当前激活凭证。

D1仍42独立替身通过/5基线预期失败/真实Qt9项NOT RUN；完整GUI/Windows/MSVC/PCAN/ABI/耐久/实车排放未验收。禁止D2/源码扩批、force/reset --hard/删改历史、Global B/Range等既有越界。唯一Checkpoint在PROJECT_STATUS，不另建状态文件。无后台下载/产品测试待恢复；安全归档后只释放本会话锁。
