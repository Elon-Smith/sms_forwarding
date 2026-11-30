"""Small source-backed harness helpers. Never accesses a modem or a network."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def source(path):
    return (ROOT / path).read_text('utf-8')


def function(path, name):
    text = source(path)
    matches = list(re.finditer(r'^[A-Za-z_][\w:<>*& ]+\b' + re.escape(name) + r'\([^;]*?\)\s*\n\{', text, re.M))
    if not matches:
        raise ValueError(f'Missing production function: {path}:{name}')
    start = matches[0].start()
    end = text.index('\n}', matches[0].end()) + 2
    return text[start:end] + '\n'


def functions(path, names):
    return '\n'.join(function(path, name) for name in names.split())


def region(path, start, end):
    text = source(path)
    begin = text.index(start)
    return text[begin:text.index(end, begin)]


def run_cpp(name, code, includes=(), sources=(), flags=()):
    output = Path(os.environ.get('TEST_OUTPUT', str(ROOT / 'build/regression')))
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=name+'-', dir=output) as temp:
        cpp, exe = Path(temp)/'test.cpp', Path(temp)/'test.exe'
        cpp.write_text(code, encoding='utf-8')
        command = [*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++17', '-Wall', '-Wextra',
                   '-Werror', '-Wno-unused-function', '-Wno-unused-variable', *flags,
                   '-include',str(ROOT/'tests/host/host_time.h'),
                   *['-I'+str(ROOT/p) for p in includes], str(cpp),
                   *[str(ROOT/p) for p in sources], '-o', str(exe)]
        subprocess.run(command, check=True, cwd=ROOT, timeout=180)
        result = subprocess.run([str(exe)], cwd=ROOT, capture_output=True, text=True,
                                encoding='utf-8', errors='replace', timeout=60)
        if result.returncode:
            raise AssertionError(f'{name}: {result.stdout}\n{result.stderr}')
        return result.stdout
