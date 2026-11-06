#!/usr/bin/env python3
"""Compile real queue header and verbatim production method bodies with test doubles.
This does not compile QObject/Qt containers, the full application, or PCAN code.
"""
from pathlib import Path
import argparse,hashlib,json,subprocess,tempfile,time

ROOT=Path(__file__).resolve().parents[2]
HERE=Path(__file__).resolve().parent
METHODS=[
 ('connections/canconmanager.cpp','void CANConManager::replace(int idx, CANConnection* pConn_p)'),
 ('connections/canconnectionmodel.cpp','void CANConnectionModel::replace(int idx , CANConnection* pConn_p)'),
 ('connections/connectionwindow.cpp','void ConnectionWindow::moveConnUp()'),
 ('connections/connectionwindow.cpp','void ConnectionWindow::moveConnDown()'),
 ('connections/canconnection.cpp','bool CANConnection::sendFrame(const CommFrame& pFrame)'),
]
MOVES=[
 ('connections/canconmanager.cpp','bool CANConManager::moveConnection(int from, int to)'),
 ('connections/canconnectionmodel.cpp','bool CANConnectionModel::moveConnection(int from, int to)'),
]
TESTS=['queue_normal','queue_full_commit','queue_empty_dequeue','queue_boundaries',
       'queue_resize_stopped','queue_wraparound','queue_spsc','send_full',
       'send_normal_and_failed','move_up_down','move_two_connections',
       'move_ui_boundaries','move_invalid_and_same','replace_still_destroys']
BASELINE_TESTS=['queue_full_commit','queue_empty_dequeue','queue_boundaries','send_full','move_two_connections']

def method(root,path,signature):
    source=(root/path).read_text()
    start=source.index(signature)
    opening=source.index('{',start)
    # Selected methods contain no braces inside strings/comments. Preserve bytes verbatim.
    depth=1;end=opening+1
    while depth:
        if source[end]=='{':depth+=1
        elif source[end]=='}':depth-=1
        end+=1
    body=source[start:end]
    return body,{'path':path,'signature':signature,'first_line':source[:start].count('\n')+1,
                 'method_sha256':hashlib.sha256(body.encode()).hexdigest(),
                 'file_sha256':hashlib.sha256((root/path).read_bytes()).hexdigest()}

def execute(argv,timeout=60):
    started=time.monotonic()
    try:
        r=subprocess.run([str(x) for x in argv],capture_output=True,text=True,timeout=timeout)
        return {'argv':[str(x) for x in argv],'exit':r.returncode,'stdout':r.stdout,'stderr':r.stderr,
                'wall_seconds':round(time.monotonic()-started,3)}
    except subprocess.TimeoutExpired:
        return {'argv':[str(x) for x in argv],'timeout':timeout,'exit':None}

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--baseline',type=Path)
    parser.add_argument('--output',type=Path,default=ROOT/'reports/BlueV8_D1_Test_Results.json')
    args=parser.parse_args()
    build=Path(tempfile.mkdtemp(prefix='BlueV8_D1_tests_'))
    results={'scope':'C++ production LFQueue header and verbatim-extracted synchronous methods with std::atomic/container/UI test doubles; NOT Qt integration, Windows or PCAN hardware validation',
             'build_directory':str(build),'compiler':execute(['/usr/bin/clang++','--version']),
             'harness_sha256':hashlib.sha256((HERE/'standalone.cpp').read_bytes()).hexdigest(),'variants':[]}
    plans=[('asan_ubsan',['-fsanitize=address,undefined'],False),
           ('asan_ubsan_debug',['-fsanitize=address,undefined','-DQT_DEBUG'],False),
           ('tsan',['-fsanitize=thread'],False)]
    if args.baseline:plans.append(('baseline_asan_ubsan',['-fsanitize=address,undefined','-DBLUEV8_BASELINE'],True))
    overall=True
    for label,flags,baseline in plans:
        source=args.baseline if baseline else ROOT
        folder=build/label;folder.mkdir()
        texts=[];evidence=[]
        for path,signature in METHODS+([] if baseline else MOVES):
            body,meta=method(source,path,signature);texts.append(body);evidence.append(meta)
        (folder/'production_methods.inc').write_text('\n\n'.join(texts)+'\n')
        binary=folder/'regression'
        compile_result=execute(['/usr/bin/clang++','-std=c++17','-O1','-g','-pthread',*flags,
            '-I'+str(HERE/'standalone_shims'),'-I'+str(source),'-I'+str(folder),HERE/'standalone.cpp','-o',binary])
        item={'name':label,'source_root':str(source),'queue_header_sha256':hashlib.sha256((source/'utils/lfqueue.h').read_bytes()).hexdigest(),
              'production_methods':evidence,'compile':compile_result,'tests':[]}
        if compile_result['exit']==0:
            for name in BASELINE_TESTS if baseline else TESTS:
                run=execute([binary,name],timeout=45)
                ok=(run['exit'] is not None and run['exit']!=0) if baseline else run['exit']==0
                if baseline and name=='move_two_connections':ok=ok and 'heap-use-after-free' in run.get('stderr','')
                if not baseline:ok=ok and not run.get('stderr')
                item['tests'].append({'name':name,'expected':'known baseline failure' if baseline else 'pass',
                                      'expectation_met':ok,**run})
                overall=overall and ok
                print(label,name,'EXPECTED_FAILURE_REPRODUCED' if baseline and ok else ('PASS' if ok else 'FAIL'),flush=True)
        else:
            overall=False;print(label,'COMPILE_FAILED',compile_result.get('stderr',''),flush=True)
        results['variants'].append(item)
    results['all_expectations_met']=overall
    args.output.write_text(json.dumps(results,ensure_ascii=False,indent=2)+'\n')
    print('Results:',args.output,flush=True)
    raise SystemExit(0 if overall else 1)

if __name__=='__main__':main()
