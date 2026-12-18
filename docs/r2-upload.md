# 采集 ZIP 上传 Cloudflare R2（issue #2）

## 维护者一次性设置（每台现场 PC 一次）

1. Cloudflare 控制台 → R2 → Manage R2 API Tokens → Create API token：权限 **Object Read & Write**，**只限 bucket `bluev8-capture`**，有效期按需要尽量短。
2. 复制页面上的 **Access Key ID** 和 **Secret Access Key**（S3 凭据，不是 Token value）。
3. 在现场 PC 的 BlueV8 SavvyCAN：**File → BlueV8 Settings…**，*Accounts and keys* 页的 R2 部分（Endpoint/Bucket 框里灰字是现在用的值，空着就保留），填入两项 → **Save** → **Test Connection**（只在 `captures/_connection-test/` 写、读、删一个测试对象）。
4. 之后自动使用：密钥在 Windows 凭据管理器（本 Windows 用户，目标名 `BlueV8/R2/bluev8-capture@<endpoint host>`），升级/卸载后仍在。更换或撤销：在 Cloudflare 撤销 token，再在同一窗口填新的、Save；本机删除用 **Clear saved key**。

注意：这种 bucket 级凭据的持有人可以读写删除整个 bucket 的对象；客户端自己只写自己的对象、不覆盖、不删除别人的对象，但服务端没有对象级隔离或配额。

## 操作员

停止采集 → 会话检查完成 → **Pack ZIP** → **Upload to R2…** → 看清目的地后按 **Upload**。也可用 **File → Upload to R2**（issue #4 7552123787）：**ZIP…** 选任一 ZIP，原样上传（不要求签名、manifest 或验收报告）；**Folder…** 选文件夹，按 **Upload** 时先打包成文件夹旁边的 `<文件夹名>.zip`（已有同名则 `_2`、`_3`…，不覆盖；打包前查空间；上传后 ZIP 保留），再照常上传。两种都由软件算 SHA-256，断点续传、远端核验、不覆盖照旧；采集中不打包、不上传。

- 对象名：`<前缀><ZIP名>`，与会话文件夹、ZIP 同名（issue #16），例如 `captures/20261209_11-44-25_DoorUnlock_KeyRun_Idle_disabler-Boost_jsv1.5_grp-Idle+Cylinders_send_S01_120s.zip`（闭缸器、Send Logic 组：savvycan-cap#2）。中文原样保留（请求中按 UTF-8 百分号编码），不截断；只有空格和 Windows 文件名不允许的字符（`< > : " / \ | ? *`、控制字符）变成 `_`。已有同名同内容 = 已上传（只核验，不重传）；同名不同内容 = 不覆盖，改用 `<名>-2.zip`、`-3`……（issue #4 7540360218）。以前写下的上传记录沿用其中的对象名。会话名的格式见 [session-metadata.md](session-metadata.md)（`session_folder_at_start`）。
- ≤16 MiB 单次 PUT；更大用 multipart：16 MiB/part、2 路并行，内存最多约 32 MiB。每个请求都带正文 SHA-256，R2 收到时核对。
- 不覆盖在写入那一刻也成立（issue #19 第 3 条）：单次 PUT 和 multipart 的最终合并（CompleteMultipartUpload）都带 `If-None-Match: *`，R2 原子判断。上传开始时查过不存在、上传期间另一台电脑传了同名对象：R2 返回 412（multipart 的这次 upload 同时被 R2 放弃），程序重新核对——是自己这个文件（之前那次合并其实成功、只是应答丢了）就算已上传；不是就按上面的同名规则改用下一个名字重新上传。
- 进度：已确认字节 + 在途字节（重试不重复计算）、速度（最近约 10 秒）、剩余时间、part 数。字节 100% 后仍显示「R2 组装/核验中，尚未完成」，直到核验通过才显示成功。
- 断网、超时、5xx、429：退避重试（每请求最多 8 次，间隔 1 s 起翻倍到 60 s）。仍失败、取消、关闭程序或密钥被拒：已确认的 part 记在 ZIP 旁的 `<ZIP>.r2upload.json`；再按 **Resume upload**，先用 ListParts 核对远端，只补缺失或不一致的 part。
- 完成后用 HEAD 核对对象大小和上传时写入的 SHA-256 元数据。单次 PUT 时 R2 已核对整个文件的 SHA-256；multipart 时 R2 只核对了每个 part，不另算整文件 SHA-256——要完整核验按 **Verify by download**（下载并比对 SHA-256）。
- **Discard unfinished upload** 只删除本 ZIP 在 R2 上未完成的 part 和本地记录；本地 ZIP 和会话文件从不自动删除。

**Capture Result 窗口里检查 FAIL 的会话（savvycan-cap#7，「检测错误的行 也可以上传，不要禁止上传，方便排错」）：**

- FAIL 的会话也能上传：Upload / Upload Selected 照样先检查，FAIL 也接着打包、上传；ZIP 里的 `acceptance.json` 记着这次检查和它的问题。上传中 Check 列照实显示 PASS 或 FAIL。
- **Select All** 只勾没上传、检查不是 FAIL 的会话；**Select FAIL** 勾所有没上传的 FAIL 会话。
- 勾上 **Hide FAIL rows** 不显示 FAIL 的行。隐藏的行不勾选（隐藏时取消勾选），Upload Selected 也跳过隐藏的行，免得上传看不见的会话；**Select** 菜单里每天的数量不算隐藏的行。正在检查或上传的、Upload Selected 还要上传的照常显示。
- ACK 没确认停下的会话（issue #17 的 `ack_error_stop`）为什么 FAIL，见 `docs/pcan-send-session.md`「ACK error stop」。

## 测试

`unit_tests/d2/tst_r2.cpp`（可执行 `bluev8_d2_r2`，Windows CI 的 `r2` 阶段）：SigV4 对 AWS 官方 S3 示例签名；进程内假 S3（`fake_s3.h`，校验每个请求的签名和正文 SHA-256）上测单次/分段上传、内存上界、取消/重启续传、篡改/缺失/未记录 part、5xx/断连/超时/429 重试、重试耗尽、凭据被拒后续传、完成应答丢失、对象丢失、不覆盖、连接测试只碰测试对象、下载核验、放弃上传，以及设置窗口和上传窗口。不连外网、不用真实密钥。

尚未做：真实 R2 测试（10/100/500 MB、单路/双路测速、断网恢复）需要维护者在测试机上用限桶测试凭据执行；现场美国网络上传速度另测。
