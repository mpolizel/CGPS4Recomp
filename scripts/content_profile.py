"""Prepare explicit offline AppContent metadata; SKU is a probe setting, not a license check."""
import argparse
import json
import struct
from pathlib import Path
import game_language
from prepare import sfo


def installed_addons(folder, title_id):
    """Entitlement labels of the add-ons unpacked in folder (<TITLE_ID>-DLC/<label>/sce_sys/param.sfo,
    launcher_backend.py), this game's only."""
    labels=[]
    for d in sorted(Path(folder).iterdir()) if folder and Path(folder).is_dir() else []:
        try:
            values=sfo((d/'sce_sys/param.sfo').read_bytes())
        except (OSError,ValueError):
            continue
        content=str(values.get('CONTENT_ID',''))
        label=content.rsplit('-',1)[-1]
        if values.get('CATEGORY')=='ac' and values.get('TITLE_ID')==title_id and len(label)==16 and label.isascii():
            labels.append(label)
    return labels[:64]


def prepare(game, out, sku='full', addons=None, language=''):
    values=sfo((game/'sce_sys/param.sfo').read_bytes())
    params=[values.get(f'USER_DEFINED_PARAM_{i}',0) for i in range(1,5)]
    if any(type(v) is not int or not 0<=v<=0xffffffff for v in params):
        raise ValueError('invalid user-defined parameter')
    if language:
        own=params[0]; params[0]=game_language.region(language,own)
        print(f'Game language: {language}'+(f' (region {params[0]} instead of {own})' if params[0]!=own else ''))
    labels=installed_addons(addons,values.get('TITLE_ID'))
    profile=dict(title_id=values.get('TITLE_ID'),sku=sku,sku_source='explicit probe setting',
                 user_params=params, installed_addons=labels,boot_attr=0)
    out.mkdir(parents=True,exist_ok=True)
    data=struct.pack('<8s5I',b'G3CONT01',{'full':3,'trial':1}[sku],*params)
    if labels:
        data=struct.pack('<8s6I',b'G3CONT02',{'full':3,'trial':1}[sku],*params,len(labels))
        data+=b''.join(l.encode('ascii') for l in labels)
    (out/'content.bin').write_bytes(data)
    (out/'content-profile.json').write_text(json.dumps(profile,indent=2)+'\n')
    print(f'AppContent profile: SKU={sku} (probe setting), user params={params}, '
          f'add-ons={", ".join(labels) or "none"}')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('game',type=Path)
    p.add_argument('--out',type=Path,default=Path(__file__).resolve().parent.parent/'out')
    p.add_argument('--sku',choices=['full','trial'],default='full')
    p.add_argument('--addons',type=Path,help='folder of unpacked add-ons (<TITLE_ID>-DLC)')
    p.add_argument('--language',default='',help='UE4 culture code (game_language.py)')
    a=p.parse_args();prepare(a.game,a.out,a.sku,a.addons,a.language)
