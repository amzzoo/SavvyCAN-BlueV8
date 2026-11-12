from pathlib import Path
from datetime import datetime
from zoneinfo import ZoneInfo
import hashlib,json,re
root=Path('/Users/yuzhang/SavvyCAN-BlueV8');r=root/'reports';ip=r/'BlueV8_D0_Integrity.json';d=json.loads(ip.read_text())
current={str(f.relative_to(root)):hashlib.sha256(f.read_bytes()).hexdigest() for f in sorted(root.rglob('*')) if f.is_file() and f.relative_to(root).parts[0] not in {'reports','.git'} and f.name!='.DS_Store'}
a=d['start_manifest'];added=sorted(current.keys()-a.keys());removed=sorted(a.keys()-current.keys());changed=sorted(k for k in current.keys()&a.keys() if current[k]!=a[k]);assert not(added or removed or changed)
u=json.loads((r/'BlueV8_D0_Upstream_Comparison.json').read_text());assert u['counts']=={'same':415,'modified':0,'local_only':0,'upstream_only':0} and not u['filesystem_mode_differences']
q=json.loads((r/'BlueV8_D0_Queue_Test_Results.json').read_text());assert q['historical_test_unchanged'] and len(q['tests'])==4 and len(q['runs'])==2
assert all(x['compile_exit']==0 and x['run_exit']==0 and not x['run_stderr'] for x in q['runs']);assert q['source_header_sha256']==current['utils/lfqueue.h']
s=(r/'BlueV8_Phase2_D0.md').read_text();assert s.count('```')%2==0
expected=None
for line in s.splitlines():
 if line.startswith('|'):
  n=len(line.strip('|').split('|'))
  if expected is None:expected=n
  else:assert n==expected,line
 else:expected=None
refs=[];bad=[]
for m in re.finditer(r'(?<![\w/])((?:[\w.-]+/)*[\w.-]+\.(?:cpp|h|yml|pro|txt)):(\d+(?:[-–]\d+)?)',s):
 name,spec=m.groups();f=root/name
 if not f.is_file():bad.append([name,spec,'missing']);continue
 v=[int(x) for x in re.split('[-–]',spec)];lo,hi=v[0],v[-1];lines=f.read_text(errors='replace').splitlines()
 if not 1<=lo<=hi<=len(lines):bad.append([name,spec,'out_of_range'])
 refs.append({'path':name,'line_spec':spec,'first_line':lines[lo-1].strip()})
assert not bad,bad
p=json.loads((r/'BlueV8_D0_PEAK_Evidence.json').read_text());assert not p['sdk_package_downloaded'] and not p['native_header_read'] and not p['native_DLL_loaded'];assert len(p['sources'])==22 and len(p['claims'])==21
now=datetime.now(ZoneInfo('Asia/Shanghai')).isoformat(timespec='seconds');h=hashlib.sha256(json.dumps(current,sort_keys=True,separators=(',',':')).encode()).hexdigest();assert len(current)==415 and h==d['canonical_start_sha256']
d.update(final_verification='passed',reviewed_at=now,final_file_count=415,final_canonical_sha256=h,added=added,removed=removed,changed=changed,all_scoped_project_contents_unchanged=True,upstream_content_baseline=u['upstream_commit'],upstream_tree=u['upstream_tree'],upstream_415_files_match=True,git_metadata_present=(root/'.git').exists(),git_commands_executed=False,qt_runtime_test_executed=False,pcan_api_or_hardware_test_executed=False,independent_cpp_test_cases=4,sanitizer_builds_executed=2,d1_started=False,source_reference_checks=refs,unresolved_source_references=bad,official_peak_source_count=22,official_sdk_file_lock_complete=False)
ip.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n')
print(json.dumps({'source_files':415,'changes':changed,'upstream_commit':u['upstream_commit'],'tree':u['upstream_tree'],'test_builds':[{'variant':x['variant'],'compile_exit':x['compile_exit'],'run_exit':x['run_exit']} for x in q['runs']],'source_references':len(refs),'unresolved':bad,'SDK_binary_lock_complete':False,'D1_started':False},ensure_ascii=False,indent=2))
