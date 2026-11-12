from pathlib import Path
import json
from datetime import datetime
from zoneinfo import ZoneInfo
root=Path('/Users/yuzhang/SavvyCAN-BlueV8/reports')
base='https://www.peak-system.com/documentation/API/PCAN-Basic.Net/html/'
sources={
'S01':{'title':'PCAN-Basic API Version History','url':'https://www.peak-system.com/support/software-information/development-kits/pcan-basic/','version':'5.1.0 section dated 2026-07-01'},
'S02':{'title':'PCAN-Basic product','url':'https://www.peak-system.com/products/software/development-packages/pcan-basic/','version':'current product page'},
'S03':{'title':'PCAN-USB product','url':'https://www.peak-system.com/products/hardware/external-pc-interfaces/pcan-usb/?L=1','version':'current hardware product page'},
'S04':{'title':'PCAN Parameters PDF','url':'https://www.peak-system.com/produktcd/Develop/PC%20interfaces/Windows/PCAN-Basic%20API/PCAN-Parameter_Documentation.pdf','version':'3.0; not a verified copy extracted from 5.1.0 SDK'},
'S05':{'title':'TPCANMsg','url':base+'68f579df-e587-a3bb-9d25-7a7a8ee93550.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S06':{'title':'TPCANTimestamp','url':base+'4f55937b-3d8f-de9e-62a9-be1b8a150f05.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S07':{'title':'TPCANStatus','url':base+'7a053f95-7aec-e8af-00c5-e3f9047c0521.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S08':{'title':'Read with TPCANTimestamp','url':base+'4535ad4b-48fd-7be4-82df-89cde1fd53ed.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S09':{'title':'Initialize','url':base+'ef4e3224-df13-e5ba-d898-33255f53f7d8.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S10':{'title':'Uninitialize','url':base+'90fe7172-5d2c-3d86-599b-74a1dfabd600.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S11':{'title':'GetStatus','url':base+'bad470ce-0edc-25dd-0348-34c8bb1650e4.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S12':{'title':'SetValue numeric','url':base+'baf7efac-6f1d-d2e8-b234-4d7f9d8cbd72.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S13':{'title':'GetValue numeric','url':base+'e56357bd-9b6d-302e-9f02-4490df52d3f1.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S14':{'title':'ReceiveEvent','url':base+'56fd40a9-11b2-4e78-91c6-f9b0089693a2.htm','version':'official parameter documentation'},
'S15':{'title':'ListenOnly','url':base+'3e5e1a2d-b990-4cc6-9908-001585cd3871.htm','version':'official parameter documentation'},
'S16':{'title':'BusOffAutoReset','url':base+'0a342681-5ade-4a4f-9bec-3a04f790f37b.htm','version':'official parameter documentation'},
'S17':{'title':'DevicePartNumber','url':base+'a75435fc-6883-4f52-8af3-06285fb7bb3d.htm','version':'official parameter documentation'},
'S18':{'title':'GetValue channel array','url':base+'f6856925-2109-619a-6b68-8b751ed1c216.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S19':{'title':'Status Frames','url':base+'080b4916-e4c0-4ebf-aec7-956dc31eb5ab.htm','version':'official BackwardCompatibility documentation'},
'S20':{'title':'Error Frames','url':base+'d8b8c576-cc90-4757-a914-4a503f9553d1.htm','version':'official BackwardCompatibility documentation'},
'S21':{'title':'TPCANMessageType','url':base+'516eda32-8490-74a5-a139-86fa5efaeb88.htm','version':'PCANBasic.NET 5.1.0 BackwardCompatibility'},
'S22':{'title':'Using Events','url':base+'4601f07f-bf14-454d-bf58-fc0bb6ae2b19.htm','version':'official event usage documentation'}
}
claims=[
('P01',['S01'],'FACT','官方版本历史包含2026-07-01发布的5.1.0；未取得SDK包字节或DLL版本资源。'),
('P02',['S03'],'FACT','PCAN-USB官方规格为CAN2.0A/B、5kbit/s至1Mbit/s、约42us时间分辨率；IPEH-002022为隔离版本，隔离规格最高500V。'),
('P03',['S15'],'FACT','ListenOnly支持初始化前设置，默认Off，断开后需重新核验；实际目标设备被动/ACK表现未测试。'),
('P04',['S14','S22'],'FACT','接收事件不是每帧计数；通知后需排空。Windows设置需先初始化；32bit托管示例不能当x64 native HANDLE ABI。'),
('P05',['S04'],'FACT','参数PDF要求重初始化后重设事件，Uninitialize之后才CloseHandle；该PDF版本为3.0。'),
('P06',['S08'],'FACT','Read接收队列最高32768条，持续读取至QRCVEMPTY；禁用接收也可能得到empty。'),
('P07',['S08'],'FACT','兼容Read文档明确BUSLIGHT/BUSHEAVY/BUSOFF返回时message/timestamp有效；不能把所有非OK返回的输出都丢弃。'),
('P08',['S06'],'FACT','文档时间单位为us且以Windows启动为基准；总us公式为micros+1000*millis+2^32*1000*millis_overflow。'),
('P09',['S07'],'FACT','文档状态可组合；OVERRUN=0x2，QOVERRUN=0x40，QRCVEMPTY=0x20，BUSOFF=0x10，BUSPASSIVE=0x40000，BUSWARNING/BUSHEAVY同为0x8。'),
('P10',['S16'],'FACT','BusOffAutoReset默认Off，读写均需已初始化通道；是否为本产品启用仍是设计/实物验证决定。'),
('P11',['S18'],'FACT','Attached channels查询先问count，再分配channel information数组；结构native sizeof及ABI未验证。'),
('P12',['S17'],'FACT','DevicePartNumber可返回IPEH-002021/002022合并字符串，不能只凭该返回区分隔离版。'),
('P13',['S19'],'FACT','Status消息以前四字节大端表达状态；忽略其普通ID/DLC；页面BusPassive显示Code与数据字节/枚举不一致，需SDK核对。'),
('P14',['S20'],'FACT','Error Frame文档定义DATA2为REC、DATA3为TEC；此为事件载荷定义，不证明目标设备一定支持或持续输出。'),
('P15',['S09'],'FACT','同进程重复初始化会失败；PCAN-View不同bitrate可返回NETINUSE；初始化本身可能reset错误状态。'),
('P16',['S10'],'FACT','Uninitialize单channel只释放自身连接；NONEBUS释放调用程序的全部channel，不是所有外部进程。'),
('P17',['S05','S21'],'FACT','TPCANMsg针对classic CAN，字段含ID/LEN/MSGTYPE/8字节DATA；FD使用单独类型与方法；native结构布局未核验。'),
('P18',['S11','S12','S13'],'FACT','官方托管5.1.0列出GetStatus/SetValue/GetValue及状态/参数语义；不替代PCANBasic.h的C ABI声明。'),
('U01',[],'UNKNOWN','Windows 5.1.0 SDK包、PCANBasic.h实际内容/哈希、x64 DLL/.lib、调用约定/结构packing及许可尚未锁定。'),
('U02',[],'UNKNOWN','Native CAN_GetStatus对瞬态overrun标志的清除副作用，驱动满队列丢新/旧及精确lost count未核实。'),
('U03',[],'HARDWARE TEST REQUIRED','候选实物版本、GUID/稳定ID能力、REC/TEC事件支持、物理被动/ACK、USB拔插/休眠/24h吞吐与时钟误差均未测试。')
]
obj={'reviewed_at':datetime.now(ZoneInfo('Asia/Shanghai')).isoformat(timespec='seconds'),'evidence_level':'Official web documentation; managed/native scopes distinguished; no SDK binaries or hardware executed','sdk_package_downloaded':False,'native_header_read':False,'native_DLL_loaded':False,'sources':sources,'claims':[{'id':i,'sources':src,'classification':cl,'statement':txt} for i,src,cl,txt in claims],'fetch_limitations':{'sdk_url':'https://www.peak-system.com/fileadmin/media/files/PCAN-Basic.zip','sdk_fetch':'web tool rejects application/zip; shell DNS unavailable','header_url':'https://www.peak-system.com/produktcd/Develop/PC%20interfaces/Windows/PCAN-Basic%20API/Include/PCANBasic.h','header_fetch':'web tool rejects text/x-c; raw fetch tool call was cancelled and was not retried'},'archive_note':'This JSON records sources and paraphrased findings, not original PDF/SDK file bytes. No original SDK/PDF SHA-256 claimed.'}
(root/'BlueV8_D0_PEAK_Evidence.json').write_text(json.dumps(obj,ensure_ascii=False,indent=2)+'\n')
print('Saved',len(sources),'official source URLs;',len(claims),'classified findings.')
