"""Package a Windows x64 build. Run from any working directory after build.cmd."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

root = Path(__file__).resolve().parents[1]
src = root / 'build'
sdk = root / 'third_party/entasis'
if (src / 'entasis.dll').read_bytes() != (sdk / 'entasis.dll').read_bytes():
    raise RuntimeError('Run build.cmd to refresh entasis.dll')

guide = (root / 'README.md').read_text('utf-8').split('## Версия с ограничением')[0]
guide = guide.replace(' В проекте эти файлы лежат в папке `build`, откуда игру также можно запустить через `launch.cmd`.', '')
lines = []
for line in guide.splitlines():
    line = line.replace('**','').replace('`','').lstrip('# ')
    if line.startswith('|'):
        if '---' in line or 'Действие' in line:
            continue
        action, keys = (value.strip() for value in line.strip('|').split('|'))
        line = f'{keys}  —  {action}'
    lines.append(line)
instructions = '\r\n'.join(lines).encode('utf-8-sig')

with ZipFile(root / 'LeWorld-Windows-x64.zip', 'w', compression=ZIP_DEFLATED, compresslevel=9) as archive:
    for name in ('LeWorld.exe', 'entasis.dll'):
        archive.write(src / name, 'LeWorld/' + name)
    for name in ('LICENSE', 'NOTICE', 'ORIGIN.txt'):
        archive.write(sdk / name, 'LeWorld/Entasis/' + name)
    archive.writestr('LeWorld/README-RU.txt', instructions)
    archive.writestr('LeWorld/compare-lod.cmd', (root/'tools/compare-lod.cmd').read_text('ascii').replace('\n','\r\n'))
    archive.writestr('LeWorld/tree-demo.cmd','@echo off\r\ncd /d "%~dp0"\r\nstart "" "LeWorld.exe" --tree-demo\r\n')
    archive.writestr('LeWorld/check.cmd', '''@echo off
cd /d "%~dp0"
for %%T in (test physics-check smoke) do (
    echo Running %%T...
    start "" /wait "LeWorld.exe" --%%T --seed 742 --report "%%T.txt"
    if errorlevel 1 (
        type "%%T.txt"
        pause
        exit /b 1
    )
)
echo OK. See test.txt, physics-check.txt and smoke.txt.
pause
'''.replace('\n','\r\n'))
