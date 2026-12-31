#!/usr/bin/env python3
"""Check silver --new and Makefile discovery without running Git."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
silver = root / 'install/bin/silver'


def main(work):
    # Only the recorder is on the project command's PATH.
    recorder = work / 'git'
    recorder.write_text(
        '#!/bin/sh\nprintf "%s %s\\n" "$PWD" "$*" >> "$CALLS"\n')
    recorder.chmod(0o755)
    calls = work / 'calls'
    env = dict(os.environ, PATH=str(work), CALLS=str(calls))

    def create(name, success=True):
        result = subprocess.run([silver, '--new', name], cwd=work,
                                env=env, capture_output=True, text=True)
        assert result.returncode == (0 if success else 1), result

    create('day-trip')
    project = work / 'day-trip'
    src = project / 'day-trip/day-trip.ag'
    rules = project / 'Makefile'
    assert calls.read_text() == f'{project} init\n'
    assert 'app day-trip\n' in src.read_text()
    assert rules.read_bytes() == (root / 'Makefile.template').read_bytes()

    for rel in ('extras/extras.ag', 'data/other.ag', 'day-trip/part/part.ag'):
        file = project / rel
        file.parent.mkdir(parents=True)
        file.touch()
    build = subprocess.check_output(
        ['make', '-n', 'all', f'SILVER={root}'], cwd=project, text=True)
    targets = [line.split('"')[-2] for line in build.splitlines()
               if ' --build ' in line]
    assert targets == ['day-trip', 'extras'], targets

    rules.write_text('custom rules')
    src.write_text('custom source')
    create('day-trip')
    assert rules.read_text() == 'custom rules'
    assert src.read_text() == 'custom source'
    create('../escape', False)
    (work / 'linked').symlink_to(project, target_is_directory=True)
    create('linked', False)
    assert not (project / 'linked').exists()
    print('Project creation, module discovery and file protection passed.')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as folder:
        main(Path(folder).resolve())
