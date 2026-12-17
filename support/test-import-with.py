#!/usr/bin/env python3
"""Check that import-with extensions preserve existing type layouts."""
import os
from pathlib import Path
import subprocess
import tempfile

install = Path(__file__).resolve().parents[1] / 'install'
silver = install / 'build/silver'

model = """class Base
    public count : i32
    intern secret : i32
    static shared : i32
    func hook [ n: i32 ] -> i32
    func read [] -> i32
        return secret

Base Child
    public tail : i32
    func total [] -> i32
        return count + tail

struct Point
    x : i32
    y : i32

enum Mode
    idle
    active

alias Parent : Base
scalar distance : f32
"""

hook = """func Base.hook [ n: i32 ] -> i32
    secret += n
    return secret
"""

probe = """Child Client
    public marker : i32
    func sum [] -> i32
        return total[] + marker

func describe [ t: Au_t ]
    log 'layout {t.ident} size {t.typesize} bytes'
    for [ m: Au_t ] in t.members
        log 'layout {m.ident} {m.member_type} {m.offset} {m.member_index} {m.access_type}'

expect func t_layout [] -> bool
    describe[ typeid[ Base ] ]
    describe[ typeid[ Child ] ]
    describe[ typeid[ Client ] ]
    describe[ typeid[ Point ] ]
    child : Client [ count: 7, tail: 5, marker: 3 ]
    return child.hook[ 40 ] == 40 && child.read[] == 40
        && child.total[] == 12 && child.sum[] == 15

app layoutcheck
    func init []
        return
"""

extra = """Base Extra
    public own : i32

func advance [ obj: Base ]
    obj.secret += 1
"""


def run(root, name, text, error=None):
    app = root / 'layoutcheck'
    source = 'import layoutmodel'
    if name:
        source += ' with ' + name
        (app / (name + '.ag')).write_text('extend layoutmodel\n\n' + text)
    (app / 'layoutcheck.ag').write_text(source + '\n\n' + probe)
    flag = '--build' if error else '--test'
    result = subprocess.run([silver, flag, app], cwd=root, timeout=10,
                            env=dict(os.environ, IMPORT=str(root)),
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True)
    if error:
        if result.returncode != 1 or error not in result.stdout:
            raise AssertionError(f'{name} expected {error}\n{text}\n{result.stdout}')
        return
    if result.returncode or '[layoutcheck] expect: 1/1 passed' not in result.stdout:
        raise AssertionError(result.stdout)
    rows = (s.strip() for s in result.stdout.splitlines())
    return [s for s in rows if s.startswith('layout ')]


def rejections():
    for declaration in ('enum Mode\n    other',
                        'class Base\n    public added : i32',
                        'Base Child\n    intern added : bool',
                        'struct Point\n    z : i32',
                        'alias Parent : i32', 'scalar distance : i64',
                        'alias Base : Child', 'enum Base\n    other',
                        'scalar Base : i32', 'class Point', 'struct Child'):
        yield declaration, 'already defined in layoutmodel'
    for modifier in ('public', 'intern', 'mutable', 'manual', 'guard',
                     'context', 'expect', 'persist', 'static', 'unmanaged'):
        yield f'{modifier} Base.added : i32', 'declare field Base.added'
    for field in ('Base.count', 'Base.secret', 'Base.shared', 'Child.tail',
                  'Point.z', 'Mode.extra'):
        yield f'{field} : string', 'declare field ' + field
    for member in ('operator Base + [ n: i32 ] -> i32', 'cast Base -> i32',
                   'construct Base [ n: i32 ]', 'post construct Base []',
                   'getter Base [ i: i32 ] -> i32', 'attrib Base.extra : i32',
                   'setter Base [ i: i32, value: i32, op: i32 ]'):
        yield member, 'inside its type'
    for method in ('Base.added', 'Child.read', 'Point.added', 'Base.secret'):
        yield f'func {method} []\n    return', 'declare the method'
    yield 'static func Base.added []\n    return', 'declare the method'
    yield 'func Base.read [] -> i32\n    return 0', 'has a body'
    yield hook.replace('n: i32', 'n: i64'), 'header does not match'
    yield hook.replace('-> i32', '-> i64'), 'header does not match'
    yield 'intern ' + hook, 'modifiers do not match'
    yield 'static ' + hook, 'modifiers do not match'
    yield hook + '\n' + hook, 'defined twice'
    yield hook.splitlines()[0], 'needs a body'


def test(root):
    for folder in ('layoutmodel', 'layoutcheck', 'build', 'share', 'tmp', 'export'):
        (root / folder).mkdir()
    for folder in ('bin', 'include', 'lib'):
        (root / folder).symlink_to(install / folder)
    base = root / 'layoutmodel/layoutmodel.ag'
    base.write_text(model + '\n' + hook)
    plain = run(root, '', '')
    base.write_text(model)
    extended = run(root, 'ExtraMembers', 'public ' + hook + '\n' + extra)
    if not any('marker' in s for s in plain) or plain != extended:
        raise AssertionError((plain, extended))
    print('Plain and extended layouts and calls match')
    cases = list(rejections())
    for index, (body, error) in enumerate(cases):
        if 'Base.hook' not in body:
            body = hook + '\n' + body
        run(root, f'Reject{index}', body + '\n', error)
    print(f'Silver rejected all {len(cases)} invalid extensions')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='silver-layout-') as directory:
        test(Path(directory))
