"""Safe archive intake and a Data directory spec traced to fixed iOS16 metadata."""
import json, os, shutil, stat, sys, tarfile
from pathlib import Path, PurePosixPath


def need(ok,message):
    if not ok:
        raise ValueError(message)


def legacy_systemgroup_guard(root, *, forbid=False, stream=None):
    """Check actual directory entries in an already read-only-mounted Data seed."""
    parent = Path(root)
    for component in ('containers', 'Shared', 'SystemGroup'):
        parent = parent / component
        try:
            mode = parent.lstat().st_mode
        except FileNotFoundError:
            return []
        need(stat.S_ISDIR(mode), 'Seed SystemGroup ancestor is not a directory: ' + str(parent))
    with os.scandir(parent) as entries:
        names = sorted(entry.name for entry in entries
                       if entry.name.startswith('systemgroup.com.apple.')
                       and entry.is_dir(follow_symlinks=False))
    if names:
        message = ('Seed contains legacy SystemGroup directories: ' + ', '.join(names) +
                   '. 历史预置目录无 metadata，会被 MCM 当孤儿删除；'
                   '本检查只识别目录名，未验证 metadata 或实际删除。')
        print(('ERROR: ' if forbid else 'WARNING: ') + message,
              file=sys.stderr if stream is None else stream)
        need(not forbid, 'Legacy SystemGroup directories forbidden')
    return names


def validate_directory_only_spec(spec):
    """Reject data the pinned APFS directory builder would silently ignore."""
    supported = {'comment', 'size_mib', 'volume_name', 'case_sensitive', 'role', 'directories', 'files'}
    need(not (set(spec)-supported), 'Unsupported Data metadata fields: '+str(sorted(set(spec)-supported)))
    need(spec.get('files') == [], 'Directory-only builder cannot import files or file metadata')
    need(spec.get('role') == 'none' and spec.get('case_sensitive') is True, 'Unsupported directory seed format')
    need(isinstance(spec.get('directories'), list), 'Directory list required')
    seen = set()
    for entry in spec['directories']:
        need(isinstance(entry, list) and len(entry)==4, 'Directory metadata must be path, uid, gid, mode')
        path, uid, gid, mode = entry
        need(isinstance(path,str) and path and all(p not in ('','.','..') for p in path.split('/')) and '\\' not in path, 'Unsafe Data path')
        need(path not in seen and ('/' not in path or path.rsplit('/',1)[0] in seen), 'Duplicate directory or missing parent')
        need(type(uid) is int and type(gid) is int and 0<=uid<2**32 and 0<=gid<2**32, 'Numeric identity required')
        need(isinstance(mode,str) and len(mode)==4 and all(c in '01234567' for c in mode), 'Octal mode required')
        seen.add(path)


def extract_source(archive,destination):
    need(not destination.exists(),'Fresh dependency destination required')
    with tarfile.open(archive,'r:gz') as source:
        members = source.getmembers(); need(0 < len(members) <= 10000,'Archive entry budget')
        roots = set(); total = 0
        for member in members:
            name = member.name.rstrip('/'); path = PurePosixPath(name)
            need(not path.is_absolute() and '\\' not in name and ':' not in name and all(p not in ('..','.git') for p in path.parts),'Unsafe source archive path')
            need(member.isdir() or member.isfile(),'Source links/special nodes refused'); roots.add(path.parts[0])
            total += member.size; need(total <= 64*1024*1024,'Archive byte budget')
        need(len(roots) == 1,'Single archive root required'); destination.mkdir(parents=True)
        for member in members:
            relative = PurePosixPath(member.name).parts[1:]
            if not relative:
                continue
            target = destination.joinpath(*relative); need(target.resolve().is_relative_to(destination.resolve()),'Archive destination escape')
            if member.isdir():
                target.mkdir(parents=True,exist_ok=True)
            else:
                target.parent.mkdir(parents=True,exist_ok=True)
                with source.extractfile(member) as src, target.open('xb') as dst:
                    shutil.copyfileobj(src,dst,1024*1024)
                target.chmod(member.mode & 0o777)
    need(not (destination/'.git').exists(),'Dependency must not be a Git repository')


def spec_from_os(source_report):
    need(source_report['error'] is None and source_report['data_source']['readback_passed'],'OS directory evidence incomplete')
    entries = source_report['data_source']['entries']; root = next(v for v in entries if v['path']=='private/var')
    need((root['uid'],root['gid'],int(root['mode'],8)) == (0,0,0o755),'Builder root metadata differs from source')
    directories = []
    for item in entries:
        if item['type'] != 'directory' or item['path']=='private/var':
            continue
        need(item['path'].startswith('private/var/'),'Unexpected source root')
        path = item['path'][len('private/var/'):]
        need(path.isascii() and all(p not in ('','.','..') for p in path.split('/')),'Unsupported directory name')
        directories.append([path,item['uid'],item['gid'],f"{int(item['mode'],8):04o}"])
    directories.sort(key=lambda v:(v[0].count('/'),v[0]))
    need(directories and len({v[0] for v in directories}) == len(directories),'Directory set differs')
    return dict(comment='Host candidate only: numeric directory metadata from fixed 20H392 OS; not a runtime-qualified Data seed',
                size_mib=1024,volume_name='Data',case_sensitive=True,role='none',directories=directories,files=[])
