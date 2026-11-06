# 上游来源与版本证据

## 2026-11-06 实际Git与许可审查Delta

固定QT6WIP与origin完整祖先已在会话003恢复并fsck通过，当前开发HEAD仍无提交main、真实index不存在；不再沿用下文历史“无.git”作为现况。511候选由407原样上游、8已知增量、95BlueV8材料和1origin文件构成。本轮U-LICENSE-004只读本地历史与针对性官方许可，未重测网络/重下载Git/重跑对象或D1测试。

逐文件blob、最早路径引入commit及作者提交日期见[文件审查](THIRD_PARTY_FILE_REVIEW.json)；日期是Git记录，不等于本轮开发时间或法定权属证明。QCustomPlot/Wireshark、QMQTT、Qt复制、Noun原图/示例均为基准已存在内容，非BlueV8新增；具体来源限制、许可与私有归档判断见[组件报告](THIRD_PARTY_COMPONENTS.md)。本轮新增许可文本/补充声明不重新许可上游，不虚构作者/转让。

## 历史记录（保留）


- 官方SavvyCAN：[collin80/SavvyCAN](https://github.com/collin80/SavvyCAN)。固定commit：[b085b6f6379f69052a66c6e2d2db6f6cd46af249](https://github.com/collin80/SavvyCAN/commit/b085b6f6379f69052a66c6e2d2db6f6cd46af249)，tree `0dbf466f2a11e1c701da683a9fbf13aaa78e641d`。来源为D0已存响应，不声称本轮重新核对浮动分支。
- D0的415个blob内容和执行位全匹配；独立规范SHA-256 `a3bf362744c751bfefe8b6bfe9414dbc6d3c8d91d29a1f8ac270c0f32b6215d8`。原始[branch](../D0_evidence/QT6WIP_branch.json)/[tree](../D0_evidence/QT6WIP_tree.json)、[比较](../BlueV8_D0_Upstream_Comparison.json)、[清单](../BlueV8_D0_Integrity.json)。不能从文件内容反推本地clone历史。
- 当前无.git，未核实origin/upstream。用户私有仓库为amzzoo/SavvyCAN-BlueV8（用户提供，未访问验证），不是版权主体证明。
- 根[LICENSE](../../LICENSE)为MIT，署名2015 Collin Kidder；[README](../../README.md)的2015–2026版权信息保留。许可允许修改/分发但须保留相应版权/许可声明；它没有把上游版权转给BlueV8。其他组件另查，不能用根MIT替代。
- D1恢复副本与415项manifest已存在，继续复用；[D1差异](../BlueV8_D1_Changes.patch)隔离本次增量。D1 422项最终清单规范摘要 `6ce4bb818aa53004cc88d91ec93b8ce6b14d2cb23cdf61b5d113fdd5179491be`，仅为该范围内容身份，不是commit或法律权属结论。

## 未来Git方案（PLANNED，未执行）

先由用户决定工作区安排；在经批准的隔离检出中取得官方完整真实历史并核对固定commit/tree/415文件，再审查移植D1与本轮文档；现有项目不可被checkout/reset/pull覆盖。分别设置upstream官方、origin私有；差异与测试按小提交保存，作者/日期用真实信息；发布tag另行审批。首次push必须批准；不使用force push或伪造上游历史。完整源码备份/历史ZIP/受限合同/SDK不能默认全部上传。

许可证、上游commit记录时间、开发完成时间、首次发表时间是不同概念；存档SHA不是第三方公证或可信时间戳。后续每次上游升级都记录旧/新commit、移植差异、许可变化和回归，不能只改branch名。
