#!/usr/bin/env python3
"""Fail on unreviewed routes, panels, task registrations or omitted test entrypoints.

Inventory integrity is not proof that every handler has been executed. Coverage
levels and remaining integration boundaries are explicit in regression_matrix.json.
"""
import json
import re
from collections import Counter
from pathlib import Path
from test_all import test_cases

ROOT=Path(__file__).resolve().parents[1]


def task_creation_counts():
    counts={}
    for path in sorted((ROOT/'components').rglob('*.cpp')):
        count=len(re.findall(r'\b(?:xTaskCreate|create_task|esp_timer_create)\s*\(',path.read_text('utf-8')))
        if count:counts[path.relative_to(ROOT).as_posix()]=count
    return counts


def main():
    matrix=json.loads((ROOT/'tests/regression_matrix.json').read_text('utf-8'))
    web=(ROOT/'components/idf_web/idf_web.cpp').read_text('utf-8')
    actual=re.findall(r'register_handler\(s_server, "([^"]+)", HTTP_(\w+), &WebInstance::(\w+)\)',web)
    expected=[tuple(row[:3]) for row in matrix['routes']]
    assert Counter(actual)==Counter(expected),'HTTP routes changed: review and update the matrix'
    panels=sorted(p.name for p in (ROOT/'code/web_src/panels').glob('*.html'))
    assert panels==sorted(matrix['panels']),'Web panels changed: review and update the matrix'
    assert task_creation_counts()==matrix['task_creation_counts'],'Task/timer registrations changed: review workers and matrix'
    cases=test_cases(ROOT/'build/regression');names={name for name,_ in cases}
    assert len(names)==len(cases),'Duplicate regression group name'
    for group in matrix['groups'].values():
        assert group['tests'] and set(group['tests'])<=names,group
        assert group['boundary'],group
    for row in matrix['routes']:
        assert row[3] in matrix['groups'] and row[4] in ('handler','component','review'),row
        assert re.search(r'\b'+row[2]+r'\(',web),row
    for group in matrix['panels'].values():assert group in matrix['groups']
    for path,symbol,group,level in matrix['tasks']:
        assert group in matrix['groups'] and level in ('handler','component','review'),symbol
        assert re.search(r'\b'+symbol+r'\(', (ROOT/path).read_text('utf-8')),symbol
    commands={str(arg).replace('\\','/') for _,cmd in cases for arg in cmd}
    js={p.relative_to(ROOT).as_posix() for directory in ('tests','tools/tests')
        for p in (ROOT/directory).glob('*test*.js')}
    assert js<=commands,'JavaScript test omitted: '+str(js-commands)
    # Historical config aliases are intentionally represented by dual_config.
    aliases=matrix['test_aliases']
    for alias,target in aliases.items():
        assert 'tools/'+target in commands
        assert ('with_name("'+target+'")') in (ROOT/'tools'/alias).read_text('utf-8')
    scripts={p.relative_to(ROOT).as_posix() for p in (ROOT/'tools').glob('test_*.py')}
    excluded={'tools/test_all.py',*['tools/'+x for x in aliases]}
    assert scripts<=commands|excluded,'Python test omitted: '+str(scripts-commands-excluded)
    print(f'Inventory verified: {len(actual)} routes, {len(panels)} panels, {len(matrix["tasks"])} workers/timers; all standalone tests connected')
    print('Coverage levels remain explicit; component/review rows are not full endpoint or hardware passes.')


if __name__=='__main__':main()
