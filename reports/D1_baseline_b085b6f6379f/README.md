# D1修改前的完整可恢复基线

415个项目文件逐字节匹配已核实commit b085b6f6379f69052a66c6e2d2db6f6cd46af249；不含reports/、.git与.DS_Store。source/为完整内容副本，manifest.json记录原文件路径、SHA-256与权限位。创建时逐个验证副本哈希；未覆盖Phase1/D0材料，未创建ZIP。

恢复时先依据manifest核对source/，再比较当前文件是否仍是本次D1产物；不要覆盖后续用户修改。需要恢复的单文件可从source/相同相对路径复制回项目；完整恢复应逐文件复核并保存后续改动。本轮仅创建备份，不执行恢复、不修改Git历史。
