# BlueV8 第三方来源与许可声明

本清单适用于保留原始历史的私有源码/研发证据归档。根[LICENSE](LICENSE)及上游文件头原样保留；本文件不把整个代码库改为MIT，不声称BlueV8取得商业闭源授权或已完成二进制发行合规。审查日期：2026-11-06，Codex参与。

- **SavvyCAN**：Copyright (c) 2015 Collin Kidder；README保留2015–2026署名。固定基准`b085b6f6379f69052a66c6e2d2db6f6cd46af249`，根MIT适用于其覆盖内容；BlueV8只记录增量，不主张上游原创。
- **QCustomPlot 2.1.1 / Wireshark维护副本**：Copyright (C) 2011–2022 Emanuel Eichhammer。`qcustomplot.cpp/.h`保留原GPL-2.0-or-later文件头；SavvyCAN在`7f0744079c86366f8a61edbbe3e137a2934d565e`引入该副本。本归档按公开GPL源码许可保留，不把Wireshark专用说明扩展成BlueV8的特别授权，也不要求为私有归档购买商业许可。完整[GPL2](LICENSES/GPL-2.0-only.txt)、[GPL3](LICENSES/GPL-3.0-only.txt)随包保存；文本文件名不改变源文件的“or later”许可。
- **QMQTT**：`mqtt/`的Ery Lee等BSD式文件头、[LICENSE](mqtt/LICENSE)、[EPL1.0](mqtt/epl-v10)、[EDL1.0](mqtt/edl-v10)和README完整保留。官方项目也同时含这些说明；这不是BlueV8新增的相互禁止许可。源码归档不删除其中任一项，不把全部mqtt文件改标MIT；具体发行选用BSD/EDL路径及组合义务另作发行审查。
- **Qt派生CommFrame**：`can_structs.h`原注释承认复制修改QCanBusFrame。Qt部分Copyright (C) 2017 The Qt Company Ltd.；[补充来源与许可声明](LICENSES/Qt-QCanBusFrame-NOTICE.txt)记录Qt5.15.2/6.9.0官方开放许可选项，随包保留[LGPL3](LICENSES/LGPL-3.0-only.txt)及上述GPL文本。比较版本不冒称最初复制版本；SavvyCAN/BlueV8增量不归为Qt原创。生产文件本轮未修改。
- **SimpleCrypt**：2011 Andre Somers，`simplecrypt.cpp/.h`原三条件BSD式声明及免责声明保留。
- **JSEdit**：2010/2011 Ariya Hidayat，`jsedit.cpp/.h`原两条件BSD式声明保留，包括既有免责声明占位文字；不擅自替权利人重写。
- **Monocypher 4.0.3**（2026-12-06，Claude Code引入，issue #4）：Copyright (c) 2017–2020 Loup Vaillant等，以各文件头为准。`third_party/monocypher/`收录官方发布包`monocypher-4.0.3.tar.gz`（SHA-256 `8cc9bc341a66249016db9bd70e9142d8d0aef9945973744b1ac05dbc55d8ee66`）中的`src/monocypher.c/.h`、`src/optional/monocypher-ed25519.c/.h`及[LICENCE.md](third_party/monocypher/LICENCE.md)，未修改。这些文件与上游Git标签`4.0.3`的差异仅在首行版本注释（及LICENCE末尾说明tests目录的段落），已核对。许可为BSD-2-Clause或CC0-1.0二选一；本项目保留原文件头及完整LICENCE，按BSD-2-Clause保留声明。用途仅限AFM逻辑包的RFC 8032 Ed25519（SHA-512）验签。选4.0.3是因为官方披露并修复了旧版本签名端在特定编译条件下的时间侧信道（[disclosures](https://monocypher.org/quality-assurance/disclosures)）。若日后分发二进制，须附带BSD声明。
- **miniz 3.0.2**（2026-12-07 Claude Code 为 #2 一键 ZIP 引入）：`third_party/miniz/` 的 `miniz.c`、`miniz.h` 与 [LICENSE](third_party/miniz/LICENSE) 原样取自上游发布包 https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip（SHA-256 `ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5`），MIT 许可，Copyright 2013-2014 RAD Game Tools and Valve Software、2010-2014 Rich Geldreich and Tenacious Software LLC。只用于写入/读回会话 ZIP；二进制分发须随附该 LICENSE。

## Noun Project 图标署名

保留上游README已有六项署名：nodes — Adrien Coquet；message — Vectorstall；signal — shashank singh；signal — juli；signal — yudi；Death — Adrien Coquet，均来自The Noun Project。其通用免费署名路径为[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)，[提供方条款](https://thenounproject.com/legal/)另有说明；本项目不主张已购买免署名许可。

原稿ID与文件在`images/sourceImages/`：2397529(nodes)、1977390(message)、3194193(Death)、1402315/1716563/1771815(signal)，各PNG及XCF原件保留。`node*`、`message*`、`signal*`、`multiplexed-signal`、`multiplexor-signal`和`skull`为上游处理/组合版本，原图并非BlueV8新作。三种signal ID与各作者的逐一对应、原始单项授权页/取得日期未独立确认；本次补齐通用许可链接和全部署名，不虚构映射或付费凭证。发行前核对原项及展示署名。

## 其他资源与边界

`icons/`、`images/LaunchScreen.png`及`help/images/`为上游图标/截图；`images/{NavBack,NavForward,PauseHS,PlayHS,ReverseHS,StopHS,move_up,move_down}.png`的独立画师/外部图标包来源未记载，按上游源码包原状保留、适用根许可范围判断，不称权利链已独立证明。`examples/`18项为上游公开样例，保留上下文；不称BlueV8实车数据或推定制造商已批准。准确路径、引入commit、许可依据与残余问题见逐文件清单。

Qt/libusb运行时、PCAN SDK/驱动和以后安装包的链接/再分发要求不由私有源码归档结论覆盖；本候选无新增原生SDK或驱动。私有GitHub不豁免第三方权利，日后公开或提供二进制前须重审。

**Windows 安装版（#2，2026-12-07）：** `BlueV8-Setup-x64.exe` 由 CI 用 NSIS 3 制作（`tools/ci/bluev8-setup.nsi`；维护者决定改用 NSIS，不再用 Inno Setup）。NSIS 许可（https://nsis.sourceforge.io/License ，2026-12-07 读取）：NSIS 本体、插件和头文件为 zlib/libpng 许可，允许任何用途包括商用、免费，致谢「appreciated but is not required」；安装包内含的 LZMA 解压模块为 CPL 1.0，但附有特别例外，明确允许把它链接进自己的程序而不受 CPL 约束（只有修改 LZMA 模块本身才适用 CPL）。只用 NSIS 自带的 MUI2 界面，未加第三方插件。安装包里的内容与便携包相同，不含 PCANBasic.dll 或 PEAK 驱动。

详细结果：[组件逐项审查](reports/IP_Evidence/THIRD_PARTY_COMPONENTS.md)、[511文件清单](reports/IP_Evidence/THIRD_PARTY_FILE_REVIEW.json)、[上游来源](reports/IP_Evidence/UPSTREAM_PROVENANCE.md)。
