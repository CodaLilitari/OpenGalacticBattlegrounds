import sys, math, hashlib, pefile, datetime
def ent(b):
    if not b: return 0.0
    c=[0]*256
    for x in b: c[x]+=1
    n=len(b); return -sum(v/n*math.log2(v/n) for v in c if v)
for path in sys.argv[1:]:
    data=open(path,'rb').read()
    print('==', path, len(data), 'sha1', hashlib.sha1(data).hexdigest(), 'md5', hashlib.md5(data).hexdigest())
    try:
        pe=pefile.PE(data=data, fast_load=True)
    except Exception as e:
        print('  not PE:', e); continue
    ts=pe.FILE_HEADER.TimeDateStamp
    print('  stamp 0x%08X %s' % (ts, datetime.datetime.fromtimestamp(ts, datetime.timezone.utc)))
    oh=pe.OPTIONAL_HEADER
    print('  imagebase 0x%X entry 0x%X linker %d.%d' % (oh.ImageBase, oh.AddressOfEntryPoint, oh.MajorLinkerVersion, oh.MinorLinkerVersion))
    for s in pe.sections:
        raw=s.get_data()
        print('  %-8s va 0x%07X vsz 0x%07X raw 0x%07X rsz 0x%07X ent %.3f' % (s.Name.rstrip(b'\0').decode('latin1'), s.VirtualAddress, s.Misc_VirtualSize, s.PointerToRawData, s.SizeOfRawData, ent(raw)))
