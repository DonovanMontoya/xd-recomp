# Sends one automation command to a running tests/ingame/run.sh session.
#   control.py screenshot|load_state|save_state PATH
#   control.py read_memory ADDRESS SIZE PATH
#   control.py write_memory ADDRESS HEXDATA
#   control.py pad_frames KEY VALUE FRAMES
# Relative paths are under build/gameplay.
from pathlib import Path
import time,sys
r=Path(__file__).resolve().parents[2]/'build'/'gameplay';c=r/'control';name=str(time.time_ns())+'.txt'
kind=sys.argv[1];body='command='+kind+'\n'
if kind in ['load_state','save_state','screenshot']:body+='path='+str((r/sys.argv[2]).resolve())+'\n'
elif kind=='read_memory':body+=f'address={sys.argv[2]}\nsize={sys.argv[3]}\npath={r/sys.argv[4]}\n'
elif kind=='write_memory':body+=f'address={sys.argv[2]}\ndata={sys.argv[3]}\n'
elif kind=='pad_frames':body+=f'port=0\n{sys.argv[2]}={sys.argv[3]}\nframes={sys.argv[4]}\n'
p=c/'request.tmp';p.write_text(body);p.rename(c/'commands'/name)
for _ in range(400):
 if (c/'processed'/name).exists():break
 if (c/'failed'/name).exists():raise SystemExit((c/'status.txt').read_text())
 time.sleep(.1)
else:raise SystemExit('Command timeout')
print(kind,'processed')
