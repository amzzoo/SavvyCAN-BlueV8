# BlueV8 第三方组件逐项归档审查

复核：2026-11-06T19:22:58.979898+08:00，Research ID R-DES-05，任务U-LICENSE-004，Codex参与。基准为已恢复SavvyCAN `b085b6f6379f69052a66c6e2d2db6f6cd46af249`，输入候选tree `65bc6a81f71e88f7794a37b2eefa9ef97086fb52`。只评估私人源码与研发证据Git归档；不把这一结论扩展到公开发布、闭源销售或二进制分发。

## 本轮结论与上轮判断的Delta

上轮只有初步文件头盘点，笼统把QCustomPlot/QMQTT/Qt/资源的发行缺口作为首次私有归档阻碍。现在有真实Git引入记录、官方许可文本、逐文件分类和针对性核验：**未发现本次私有源码归档的确定禁止项；保留原声明并补齐本轮声明后，可准备本地commit。** 私有不豁免许可，也不等于完整权利链证明。下表来源限制继续保留，公开/二进制发行另审。没有删除或替换未知来源资源，没有购买/虚构商业许可，没有把全部上游遗留风险说成BlueV8新增。

[逐文件审查JSON](THIRD_PARTY_FILE_REVIEW.json)包含511项准确路径、blob/SHA-256、字节、来源分类、可否私有归档、声明和未确认事项；其中407上游原样、8已记录D1/.gitignore增量、95BlueV8材料、1origin文件。它不是逐行人工代码审计的声明。修订后最终tree/清单见`../Development/backup-runtime/license-review-004/candidate-tree.json`。

## 组件与私有GitHub判断

| 范围 | 实际来源与证据 | 私有源码归档 | 必须保留/本轮处理 | 未确认项与后续边界 |
|---|---|---|---|---|
| SavvyCAN其余源码 | 根MIT、2015 Collin Kidder/README 2015–2026；真实固定祖先；7生产+7测试为D1既有增量 | 可以，遵守MIT范围与个别文件条款 | 根LICENSE、原作者、历史、D1证据及Codex参与 | 不自动把MIT覆盖第三方；不把审批当人类原创/权利转让 |
| QCustomPlot两文件 | 2015引入`5831ca775bd553dba75b5dfd221b99c6b6c27bc3`；2026改用Wireshark副本`7f0744079c86366f8a61edbbe3e137a2934d565e`；官方Wireshark v4.6.0文件头同样GPL-2.0-or-later | 可以按公开GPL源码许可保留；私有归档不要求先买闭源商业许可 | 原Emanuel Eichhammer版权、SPDX及Wireshark说明不改；新增GPL2/GPL3全文；不宣称获得专属特许 | 后续链接发布须采用兼容许可路径；商业闭源权利未取得。本归档不把专给Wireshark的说明扩大为BlueV8特别授权 |
| QMQTT 38文件 | 上游`c1661fd74ec81b8f13b2a1a563b425a34fc16a08`引入；31个C++/头文件中29有BSD式头、2个WebSocket cpp无单文件头。官方emqX/qmqtt同样保留EPL/EDL顶层、BSD头与README | 可以保留全部现有许可；顶层与文件头差异并非禁止归档的证据 | mqtt/LICENSE、edl-v10、epl-v10、README及文件头都保留；无头路径为mqtt/qmqtt_websocket.cpp、mqtt/qmqtt_websocketiodevice.cpp，属于项目许可覆盖，未擅填作者 | 发布前记录选用BSD/EDL兼容路径和具体文件义务；不能误套另一产品EMQX Broker的BSL变更 |
| Qt派生CommFrame | can_structs.h:14–18自承复制，`64173ef85c8a21704edc51182cf60fd42546ac73`引入；与Qt6.9.0有8组连续4行以上相同代码，Qt5.15.2也有开放许可选项 | 可以按Qt开放源码条款保留；不需要因没有商业Qt合同而禁止私有源码归档 | 新增Qt-QCanBusFrame-NOTICE补充Qt Company 2017版权、官方比较版本/许可选项，附LGPL3/GPL2/GPL3全文；生产头文件不改、MIT不覆盖Qt部分 | 最初精确复制版本UNKNOWN；比较不证明精确版本。商业Qt授权/最终二进制链接义务未验收，发布前核定 |
| SimpleCrypt两文件 | 同一`c1661fd...`上游引入；Andre Somers 2011三条件BSD式头 | 可以 | 保留原版权、条件、非背书条款和免责声明；不修正原文“#######”缺陷 | 发行包需包含原notice，不能虚构权利人更正 |
| JSEdit两文件 | jsedit.cpp/.h有Ariya Hidayat 2010/2011两条件BSD式头；本轮511项审查补识别 | 可以 | 保留头部，补到根第三方入口；原免责声明中的占位字样不擅改 | 源码保留声明足够支持本次归档，不声称有特别合同 |
| Noun Project 21项原稿/衍生图 | images/sourceImages有6组PNG/XCF，README六条原作者署名；上游`db3b431cb642722261c2d7d1685b05ffe30a59dc`引入。提供方通用免费路径CC BY3.0 | 按署名路径私有原状归档，保留来源限制；不声称有付费免署名权 | 根notice补许可链接、原图ID、原有全部作者和上游修改说明；保留12原稿与9衍生图 | 未取得单项历史授权页/获取日期；三个signal ID不能与作者逐一确认。没有“全部图片已完成权利清算”的结论；公开/商用发布前核单项授权和显示署名 |
| 8个toolbar小图 | images/{NavBack,NavForward,PauseHS,PlayHS,ReverseHS,StopHS,move_up,move_down}.png；上游引入记录存在，无个别许可头 | 按上游MIT源码包范围保留；未发现明确禁止条款 | 保留原件、上游版权与本说明，不冒认BlueV8作者、不猜来源包 | 画师/是否外部图标包UNKNOWN；下一步查提交者来源说明或权利人许可，不先删换，也不把猜测当事实 |
| 其余32图标/截图 | icons/6项、LaunchScreen1、help/images/25项；Git引入记录及根MIT，无相反文件声明 | 可私有原状保留 | 保留上游说明/品牌背景与来源 | MIT源码包不等于取得商标背书或独立画师权利链；未来重新品牌化/二进制发行再审 |
| examples/18项 | 三个DBC、样例JS及多格式公开日志；2015样例引入提交d29dc9c...说明部分为同一Tesla Model S样本；ThinkCity DBC在c590384...加入，无单独限制头 | 可按上游公开样例与MIT范围私有归档 | 保留原样和样例上下文，不把它们作为BlueV8实车采集或兼容结论；不运行主动通信示例 | 制造商/原数据库独立权利链未取得；不是本次新增采集。对外售卖数据库另审 |
| Qt/libusb/PCAN运行时/SDK | 构建引用不是已打包文件；候选与既有完整历史规则审查未发现原生PCAN包 | 当前没有待上传SDK/驱动包 | 不新增、不下载SDK、不认定再分发获准 | 安装包/链接/驱动分发是以后发行门，不据此阻断不存在的文件 |

## 511文件内容与体积审查

输入tree共13,326,776字节，无缓存/临时/受限SDK路径命中、无秘密规则命中、无超过5MiB文件。最大为qcustomplot.cpp 1,306,645字节，必要源文件；第二为MicrochipLog.log 757,950字节。样例格式虽含相同样本，是既有导入格式示例，原图XCF是来源证据；本轮不为减体积破坏上游素材。所有大于100KiB项均在JSON中列明。

补充发现并分流：三个unit_tests/test_obd2_{pids,poller,window}.cpp含上游VIN样式测试常量；无用户采集关联，保留其fixture用途，不声称它们必为虚构或已匿名化。两个CHATGPT_HISTORY_ACCESS报告有本用户目标聊天URL/ID，无聊天正文或Token；仅当前私有证据归档，未来公开副本须另行脱敏。github/githubcache.cpp是缓存实现源码，不是缓存数据。MQTT README中的user/password是公开示例，公共OAuth client ID也不等于client secret。

.git、backup-runtime、415源码恢复副本、原ZIP、.DS_Store和pycache均排除并原样保留本地；不把所有未跟踪文件直接git add。新增511文件审查JSON和四个LICENSES文件是本轮必要证据/声明，单独纳入最终增量清单，不冒充输入tree原有内容。

## 官方资料与限制（访问2026-11-06）

- [FSF私人修改FAQ](https://www.gnu.org/licenses/gpl-faq.html#GPLRequireSourcePostedPublic)：阅读搜索摘录；直接全文访问超时，不声称取得网页原件。GPL/LGPL完整文本从[Qt官方v6.9.0 LICENSES](https://github.com/qt/qtserialbus/tree/v6.9.0/LICENSES)取得，逐字Git blob校验匹配，原始文本哈希留存。
- [Wireshark官方QCustomPlot头](https://github.com/wireshark/wireshark/blob/v4.6.0/ui/qt/widgets/qcustomplot.h)、[QCustomPlot官网](https://www.qcustomplot.com/)；官网license子页不可达，不虚构访问成功。
- [QMQTT官方LICENSE](https://github.com/emqx/qmqtt/blob/master/LICENSE)、[源头](https://github.com/emqx/qmqtt/blob/master/src/mqtt/qmqtt.h)及两WebSocket cpp开头；返回blob ID已冻结，不能把master当固定版本。
- [Qt6.9.0 QCanBusFrame](https://github.com/qt/qtserialbus/blob/v6.9.0/src/serialbus/qcanbusframe.h)、[Qt5.15.2头](https://github.com/qt/qtserialbus/blob/v5.15.2/src/serialbus/qcanbusframe.h)。code.qt.io访问失败后使用官方GitHub镜像。
- [Noun许可政策](https://thenounproject.com/legal/)、[CC BY3.0法律文本](https://creativecommons.org/licenses/by/3.0/legalcode)：通用条款可读；本轮三个单项图标页面访问失败，未外推为逐项授权已独立取得。
- [GitHub私有仓库条款](https://docs.github.com/en/site-policy/github-terms/github-terms-of-service#e-private-repositories)：私有保密不豁免上传第三方内容的权利责任。归档是源码复制，应保留相应许可；不把“private”当免授权理由。

资料原始结果、比较块与引入日志在`../Development/backup-runtime/license-review-004/`，关键URL/blob/访问失败和逐文件结论在JSON。无网络/对象完整性/D1测试重跑。

## 历史初步盘点（保留，后续结论以上文为准）

# 第三方组件初步清单与发布缺口

2026-11-06依据实际本地文件建档；这是部分组件盘点，不是完整SBOM或许可清算结论。没有安装/发布包可作二进制依赖验证。

| 组件/范围 | 已读取的证据 | 当前判断与待办 |
|---|---|---|
| SavvyCAN固定上游 | 根LICENSE:1–21，MIT，2015 Collin Kidder；README:1–2 | 保留原版权和许可；BlueV8只声明增量，MIT不自动适用于全部捆绑组件。 |
| QCustomPlot 2.1.1 | qcustomplot.h:3–20、qcustomplot.cpp:3–17，Emanuel Eichhammer，SPDX GPL-2.0-or-later；另提到给予Wireshark的许可 | 本地标记与“全MIT”表述冲突；BlueV8可适用许可/完整GPL文本/任何商业或特殊授权UNKNOWN。发布前核对来源及组合分发条件，不默认Wireshark授权延伸至BlueV8。 |
| QMQTT/mqtt | mqtt/LICENSE:1–2称EPL1.0/EDL1.0双许可；edl-v10/epl-v10存在；qmqtt.h:4–28含BSD式条件，README:104–107称New BSD | 文件级许可与顶层说明不一致；版本来源/适用授权需要核查。保留所有现有文本，不自行择一掩盖。 |
| SimpleCrypt | simplecrypt.h:1–30，2011 Andre Somers，三条件BSD式声明 | 原文保留；二进制配套notice待发布范围核对。 |
| Qt依赖/可能派生代码 | CMakeLists.txt的Qt模块；can_structs.h:14–18明确注释复制修改Qt类 | Qt版本/许可路线、具体复制来源和授权链UNKNOWN；不能仅凭开源注释认定已满足要求。新增BlueV8表达需与Qt来源分开。 |
| libusb可选依赖 | connections/picoflexray.cpp:7–8，CMakeLists.txt中可选libusb | 最终构建是否包含、版本/链接方式/许可与部署清单UNKNOWN；未引入BlueV8新依赖。 |
| PEAK SDK/PCANBasic DLL/.lib/驱动 | D0官方资料索引，无原生SDK包字节 | 原包许可/签名/ABI/再分发UNKNOWN；不自动打包驱动或上传SDK。 |
| 图标/图像/帮助/示例DBC/其他捆绑源码 | icons/、images/、help/、examples/、dbc/等实际目录 | 逐文件作者/许可/数据保密性尚未完整盘点，禁止视为BlueV8原创或假定全部MIT。 |

本地详细版权文本见原文件；根THIRD_PARTY_NOTICES是审查入口，不代替完整许可证副本。后续SBOM至少保存组件ID/版本、来源URL与commit、源/二进制哈希、作者、许可证原文/表达式、修改、链接/分发方式、义务、权限证明、审查与产品版本。

这些缺口须在对外分发/版权申请的范围声明前处理；不影响本轮只做文档，不擅自改许可或删除第三方代码。
