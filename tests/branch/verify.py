"""Compare the first clean suffix to every restored copy, boundary by boundary."""
import argparse
import csv
from collections import Counter
import hashlib
import json
import statistics
from pathlib import Path


class Mismatch(ValueError):
    pass


def require(condition, message):
    if not condition:
        raise Mismatch(message)


def equal(expected, actual, label):
    if expected == actual:
        return
    if isinstance(expected, dict) and isinstance(actual, dict):
        require(expected.keys() == actual.keys(), label + ': field set')
        for key in expected:
            equal(expected[key], actual[key], f'{label}.{key}')
    if isinstance(expected, list) and isinstance(actual, list):
        require(len(expected) == len(actual), f'{label}: count {len(expected)} != {len(actual)}')
        for i, (left, right) in enumerate(zip(expected, actual)):
            equal(left, right, f'{label}[{i}]')
    if isinstance(expected, str) and isinstance(actual, str) and label.endswith('.mt'):
        for i in range(0, len(expected), 8):
            if expected[i:i+8] != actual[i:i+8]:
                raise Mismatch(f'{label}[{i//8}]: {expected[i:i+8]} != {actual[i:i+8]}')
    raise Mismatch(f'{label}: {str(expected)[:80]} != {str(actual)[:80]}')


def state(row):
    return {k:v for k,v in row.items() if k not in ('n','event')}


def puff(row):
    return [p for p in row['plants'] if p[1:4] == [5,7,8] and p[4] > 0]


def validate(rows, kind, count, label, actions):
    intervention = kind == 'B'
    events = [(0,'root' if kind=='prefix' else 'parent')]
    if intervention:
        events.append((0,'puff_5_7'))
    for step in range(1,count+1):
        events.append((step,'advance'))
        if kind!='prefix':
            events.extend((step,a['event']) for a in actions if a['at']==step)
    require(len(rows) == len(events), label + ': wrong boundary count')
    first = rows[0]
    require(first['n']==0 and first['event']==('root' if kind=='prefix' else 'parent'), label + ': origin')
    if kind != 'prefix':
        require(not puff(first) and first['zombies'], label + ': invalid parent')
    if intervention:
        second=rows[1]
        require(second['event']=='puff_5_7' and second['n']==0 and second['tick']==first['tick']
                and len(puff(second))==1 and len(second['plants'])==len(first['plants'])+1,
                label + ': intervention did not take effect at the parent tick')
    lengths={'plants':11, 'zombies':15, 'items':5, 'projectiles':3, 'cards':5}
    for i,row in enumerate(rows):
        n,event=events[i]
        where=f'{label} boundary {i}'
        require(row['x87']==0x027f and row['mxcsr']==0x1f80,where + ': FP profile')
        require(0<=row['crt']<2**32 and row['app']==10000,where + ': clocks/CRT')
        require(row['ui']==3 and row['n']==n and row['event']==event, where + ': order')
        if event in ('ice_1_4','doom_5_5'):
            target=[1,4,14] if event=='ice_1_4' else [5,5,15]
            before=rows[i-1]
            require(not any(p[1:4]==target for p in before['plants'])
                    and any(p[1:4]==target for p in row['plants'])
                    and before['sun'] > row['sun'],where + ': missing base action')
        require(row['tick']==first['tick']+n and row['mj']==first['mj']+n, where + ': update count')
        require(len(row['mt'])==624*8 and 0<=row['cursor']<=624 and len(row['poolKeys'])==7,
                where + ': incomplete auxiliary state')
        require(len(row.get('effectKeys', [])) == 5
                and all(type(k) is int and 0 < k <= 0xffff for k in row['effectKeys']),
                where + ': incomplete effect keys')
        require(len(row['cards'])==10 and all(len(item)==size for field,size in lengths.items()
                                               for item in row[field]), where + ': bad entity row')
    require(any(r['cursor']!=first['cursor'] or r['mt']!=first['mt'] for r in rows)
            or count<100, label + ': no observed MT activity')


def fp_evidence(folder, prefix, horizon, order, actions):
    with (folder/'raw-fp.csv').open(newline='') as file:
        events=list(csv.DictReader(file))
    expected=[('prefix',0)]+[('advance',i) for i in range(1,prefix+1)]
    for i, branch in enumerate(order):
        expected.append(('pass',i))
        if branch=='B':
            expected.append(('plant',1+prefix))
        for j in range(1,horizon+1):
            expected.append(('advance',j))
            expected.extend(('plant',1+prefix+j) for op in actions if op['at']==j)
    equal(expected,[(e['event'],int(e['index'])) for e in events],order+' FP log')
    return dict(Counter(f"{e['event']}/{e['x87_flags']}/{e['mxcsr_flags']}" for e in events))


def verify(root):
    run=json.loads((root/'run.json').read_text())
    prefix,horizon=run['prefix'],run['horizon']
    equal('masked-clear-v1',run['fp_profile'],'FP profile')
    schedules={'empty-v1':[], 'ice-doom-v2':[{'event':'ice_1_4','at':200}, {'event':'doom_5_5','at':700}]}
    equal(schedules[run['base']['version']],run['base']['actions'],'base')
    equal({'action':'puff','row':5,'column':7,'at':0},run['B'],'intervention')
    hashes={}
    capture_us=[]
    restore_us=[]
    sizes=[]
    waves=[]
    flags={}
    groups={'prefix':[], 'A':[], 'B':[]}
    for order in ('ABA','BAB'):
        folder=root/order
        require((folder/'finished').read_text().strip()=='completed', order+': incomplete worker')
        log=(folder/'probe.log').read_text().splitlines()
        require(log[0]==f"layout ok {run['seed']} {prefix} {horizon} {order}",order+': runtime profile')
        equal(log[1], 'base '+run['base']['version'], order+': base profile')
        flags[order]=fp_evidence(folder,prefix,horizon,order,run['base']['actions'])
        require('31 checks, 0 failures' in (folder/'selfcheck.log').read_text(),order+': selfcheck')
        captures=[line.split() for line in log if line.startswith('capture ')]
        restores=[line.split() for line in log if line.startswith('restore ')]
        require(len(captures)==1 and [r[1] for r in restores]==['1','2'],order+': missing native calls')
        sizes.append(int(captures[0][1]))
        require(sizes[-1]>0,order+': empty checkpoint')
        capture_us.append(int(captures[0][2]))
        restore_us.extend(int(r[2]) for r in restores)
        wave_bytes=(folder/'waves.bin').read_bytes()
        require(len(wave_bytes)==4000,order+': wave list length')
        waves.append(hashlib.sha256(wave_bytes).hexdigest())
        groups['prefix'].append(folder/'prefix.jsonl')
        for i,kind in enumerate(order):
            path=folder/f'{i}-{kind}.jsonl'
            if i==0:
                groups[kind].insert(0,path)
            else:
                groups[kind].append(path)
    equal(waves[0],waves[1],'initial wave table')
    equal(sizes[0],sizes[1],'board size')
    parent=None
    results={}
    checked=0
    for kind,paths in groups.items():
        reference=None
        for path in paths:
            label=path.relative_to(root).as_posix()
            raw=path.read_bytes()
            hashes[label]=hashlib.sha256(raw).hexdigest()
            rows=[json.loads(line) for line in raw.splitlines()]
            if reference is None:
                reference=rows
            else:
                equal(reference,rows,label)
                equal(hashes[paths[0].relative_to(root).as_posix()],hashes[label],label+' SHA256')
                checked+=len(rows)
            validate(rows,kind,prefix if kind=='prefix' else horizon,label,run['base']['actions'])
            if kind=='prefix':
                parent=state(rows[-1])
            else:
                equal(parent,state(rows[0]),label+' parent')
            last=rows[-1]
            results[kind]={'boundaries_per_trace':len(rows),'copies':len(paths),
                           'first_tick':rows[0]['tick'],'last_tick':last['tick'],
                           'first_wave':rows[0]['wave'],'last_wave':last['wave'],
                           'last_sun':last['sun'],'last_zombies':len(last['zombies']),
                           'last_plants':len(last['plants'])}
    return dict(status='matched',seed=run['seed'],prefix=prefix,horizon=horizon,base=run['base'],B=run['B'],
                wave_table_sha256=waves[0],compared_boundaries=checked,raw_fp_counts=flags,
                traces=results,sha256=hashes,board_bytes=sizes,capture_us=capture_us,
                restore_us=restore_us,median_restore_us=statistics.median(restore_us),
                scope='EN 1051, controlled board updates, recorded projection only')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory',type=Path)
    args=parser.parse_args()
    try:
        result=verify(args.directory)
    except (ValueError, OSError, KeyError, TypeError, IndexError) as exc:
        result={'status':'failed','reason':str(exc)}
    text=json.dumps(result,indent=2)
    (args.directory/'verification.json').write_text(text+'\n')
    print(text)
    raise SystemExit(int(result['status']!='matched'))


if __name__=='__main__':
    main()
