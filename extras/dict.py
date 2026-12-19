import opencc,pathlib
p=pathlib.Path(opencc.__file__).parent/'dictionary'/'TSCharacters.txt'
m={ord(a):ord(b.split()[0]) for l in p.read_text().splitlines() if '\t' in l for a,b in [l.split('\t')[:2]] if len(a)==1 and len(b.split()[0])==1}
with open('sdk.nosync/esp32/components/muse/offline/simp.h','w') as f:
 f.write('// Character mapping derived from OpenCC TSCharacters.txt (Apache-2.0)\nstatic const unsigned short simp[20992]={\n')
 for a,b in sorted(m.items()):
  if 0x4e00<=a<0xa000 and 0x4e00<=b<0xa000:f.write('[%d]=%d,\n'%(a-0x4e00,b))
 f.write('};\n')
