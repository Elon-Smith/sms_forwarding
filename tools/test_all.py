#!/usr/bin/env python3
"""Portable host/JavaScript regression entry point; no device or external messages."""
import argparse, hashlib, json, os, subprocess, sys, time
from datetime import datetime, timezone
from pathlib import Path
from test_functional import SUITES
ROOT=Path(__file__).resolve().parents[1]
def source_snapshot():
    paths=subprocess.check_output(['git','ls-files','-z','--cached','--others','--exclude-standard'],cwd=ROOT).decode('utf-8').split('\0')
    return {p:hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in sorted(set(paths)) if p and (ROOT/p).is_file()}

def test_cases(output,require_sdk=False):
    tests=[(n,[sys.executable,'-X','utf8',f'tools/test_{n}.py']) for n in (
        'dual_dispatch','dual_config','dual_owner','dual_sms','dual_push','ap_provisioning','cellular_http',
        'daily_heartbeat','modem_refresh','modem_uart','scheduled_sms_health','sms_timestamp','web_performance',
        # 上游 1.1.8 新增的回归
        'pdu_decode','inbox_and_config_fixes','esim_lpa_fixes')]
    tests += [(Path(f).stem,['node',f]) for f in ('tests/ap_provisioning_ui_test.js','tests/keepalive_ui_test.js',
        'tests/modem_refresh_ui_test.js','tests/dual_target_ui_test.js','tools/tests/test_scheduled_sms_ui.js',
        'tests/inbox_and_status_ui_test.js')]
    for sim in ('1','2'):
        for name in ('ui_notifications_test','web_loading_test'):
            tests.append((name+'_sim'+sim,['node','tests/'+name+'.js']))
    tests += [(name,[sys.executable,'-X','utf8','tools/test_functional.py','--suite',name]) for name in SUITES]
    tests += [('regression_inventory',[sys.executable,'-X','utf8','tools/test_regression_inventory.py'])]
    tests += [('javascript_syntax',['node','--check','code/web_src/app.js']),
              ('web_resources',[sys.executable,'-X','utf8','tools/build_web_assets.py','--check']),
              ('sdk_and_delivery',[sys.executable,'-X','utf8','tools/test_sdk_suite.py',
                '--report',str(output/'sdk-results.json')]+(['--require-sdk'] if require_sdk else []))]
    return tests

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--require-sdk',action='store_true',help='Fail if any SDK test is skipped')
    args=parser.parse_args()
    output=Path(os.environ.get('TEST_OUTPUT',str(ROOT/'build/regression')));output.mkdir(parents=True,exist_ok=True)
    tests=test_cases(output,args.require_sdk)
    started=datetime.now(timezone.utc).isoformat()
    snapshot=source_snapshot()
    manifest=output/'source-manifest.json'
    manifest.write_text(json.dumps(snapshot,ensure_ascii=False,indent=2)+'\n','utf-8')
    results=[]
    for name,cmd in tests:
        start=time.monotonic()
        with (output/(name+'.log')).open('w',encoding='utf-8') as log:
            env={**os.environ,'PYTHONUTF8':'1'}
            if name.endswith(('_sim1','_sim2')):env['TEST_SIM']=name[-1]
            try:
                run=subprocess.run(cmd,cwd=ROOT,stdout=log,stderr=subprocess.STDOUT,env=env,timeout=600)
                returncode=run.returncode
            except (OSError,subprocess.TimeoutExpired) as exc:
                log.write(str(exc)+'\n');returncode=1
        status='passed' if returncode==0 else 'failed'
        if name=='sdk_and_delivery' and returncode==0:
            status=json.loads((output/'sdk-results.json').read_text('utf-8'))['status']
        results.append({'name':name,'passed':status=='passed','status':status,'exit_code':returncode,'seconds':round(time.monotonic()-start,2)})
        print(name+': '+status.upper(),flush=True)
    (output/'results.json').write_text(json.dumps(results,indent=2)+'\n','utf-8')
    unchanged=source_snapshot()==snapshot
    success=unchanged and all(r['exit_code']==0 for r in results)
    summary={'status':('passed' if all(r['passed'] for r in results) else 'partial') if success else 'failed',
             'started_utc':started,'finished_utc':datetime.now(timezone.utc).isoformat(),
             'git_head':subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
             'source_manifest_sha256':hashlib.sha256(manifest.read_bytes()).hexdigest(),
             'source_unchanged_during_run':unchanged,'require_sdk':args.require_sdk,
             'groups':len(results),'passed':sum(r['passed'] for r in results),
             'failed':[r['name'] for r in results if r['exit_code']!=0],
             'partial':[r['name'] for r in results if r['status']=='partial'],
             'device_accessed':False,'hardware_acceptance':False}
    (output/'summary.json').write_text(json.dumps(summary,indent=2)+'\n','utf-8')
    if not unchanged:print('FAILED: source changed during this run; rerun against a stable source snapshot.')
    return 0 if success else 1
if __name__=='__main__':raise SystemExit(main())
