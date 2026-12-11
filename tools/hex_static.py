import glob,binascii
for f in sorted(glob.glob(r'G:\sgl界面\ref460\sta_files\*'))[:6]:
    d=open(f,'rb').read()
    print(f.split('\\')[-1], len(d))
    print('  ',binascii.hexlify(d[:32]).decode())
    print('  ',d[:80])
