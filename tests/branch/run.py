"""Launch independent EN 1051 games in offline, disposable Wine containers."""
import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import subprocess
import uuid

REPO = Path(__file__).resolve().parents[2]
IMAGE = os.getenv('PVZ_IMAGE', 'pvz-worker-wine:local')
PROFILE = '952094b4692b32b00430ced621b76271753cbec731d6d395c812046551f7120e'
FLAGS = ['docker', 'run', '--pull=never', '--rm', '--network', 'none',
         '--user', f'{os.getuid()}:{os.getgid()}', '--env', 'HOME=/tmp/pvz',
         '--env', 'USER=game', '--env', 'LOGNAME=game',
         '--cap-drop', 'ALL', '--security-opt', 'no-new-privileges', '--shm-size', '256m']


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def invoke(order, out, config, game, binaries, image):
    folder = out / order
    folder.mkdir()
    name = 'avz-ab-' + uuid.uuid4().hex
    cmd = [*FLAGS, '--name', name, '-v', f'{game}:/input.zip:ro',
           '-v', f'{binaries}:/pkg:ro', '-v', f'{REPO}/tests/branch:/probe:ro',
           '-v', f'{folder}:/out', image, 'timeout', '80s', 'bash', '/probe/worker.sh',
           *map(str, config), order]
    with (folder / 'worker.log').open('wb') as log:
        try:
            ret = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, timeout=105)
        except subprocess.TimeoutExpired:
            # Only our unique, disposable test worker can be stopped here.
            subprocess.run(['docker', 'stop', '-t', '1', name], check=False)
            raise
    if ret.returncode:
        print((folder / 'worker.log').read_text(errors='replace')[-1500:])
        raise RuntimeError(f'{order} worker failed, see {folder}')
    print(order, (folder / 'probe.log').read_text(), flush=True)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('archive', type=Path)
    cli.add_argument('output', type=Path)
    cli.add_argument('--seed', type=int, default=816000921)
    cli.add_argument('--prefix', type=int, default=680)
    cli.add_argument('--horizon', type=int, default=900)
    cli.add_argument('--base', choices=['empty-v1','ice-doom-v2'], default='empty-v1')
    args = cli.parse_args()
    game = args.archive.resolve(strict=True)
    if digest(game) != PROFILE:
        cli.error('unrecognized game archive')
    if not (0 < args.seed < 2**31 and 600 <= args.prefix <= 2000 and 1 <= args.horizon <= 5000):
        cli.error('expected a positive 31-bit seed, prefix 600..2000, horizon 1..5000')
    if args.base=='ice-doom-v2' and args.horizon<700:
        cli.error('ice-doom-v2 requires at least 700 suffix updates')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    binaries = out / 'bin'
    binaries.mkdir()
    image = subprocess.check_output(['docker','image','inspect',IMAGE,'--format','{{.Id}}'],text=True).strip()
    revision = subprocess.check_output(['git','-C',str(REPO),'rev-parse','HEAD'],text=True).strip()
    with (out / 'build.log').open('wb') as log:
        subprocess.run([*FLAGS, '-v', f'{REPO}:/repo:ro', '-v', f'{binaries}:/out',
                        image,'bash','/repo/tests/branch/build.sh', revision],check=True,stdout=log,stderr=subprocess.STDOUT)
    schedule = args.base == 'ice-doom-v2'
    config = [args.seed,args.prefix,args.horizon,int(schedule)]
    actions = ([{'event':'ice_1_4','at':200}, {'event':'doom_5_5','at':700}]
               if schedule else [])
    sources = [*REPO.glob('inc/*.h'), *REPO.glob('src/avz_*.cpp'),
               *REPO.glob('tools/injector/src/*.*'), *[p for p in REPO.glob('tests/branch/*.*')
                                                      if p.suffix in ('.sh','.py','.cpp','.inc')],
               REPO / 'tools/en1051/build.sh', REPO / 'tools/en1051/selfcheck.cpp']
    meta = dict(seed=args.seed,prefix=args.prefix,horizon=args.horizon,
                profile=PROFILE,image=image,base={'version':args.base,'actions':actions},
                fp_profile='masked-clear-v1',
                B={'action':'puff','row':5,'column':7,'at':0},
                git_base=revision,
                sources={str(p.relative_to(REPO)):digest(p) for p in sorted(sources)},
                binaries={p.name:digest(p) for p in binaries.iterdir()})
    (out / 'run.json').write_text(json.dumps(meta, indent=2)+'\n')
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
        jobs=[pool.submit(invoke,order,out,config,game,binaries,image) for order in ('ABA','BAB')]
        for job in jobs:
            job.result()
    subprocess.run(['python3','-B',str(REPO / 'tests/branch/verify.py'),str(out)],check=True)
    subprocess.run(['python3','-B',str(REPO / 'tests/branch/test_verify.py'),str(out)],check=True)


if __name__=='__main__':
    main()
