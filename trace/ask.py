"""usage: ask.py REG[,REG...] KEY[,KEY...] [LIMIT]  - distinct combinations of register and header values"""
import sys, io, contextlib, collections
args = sys.argv; sys.argv = ['match.py', 'ffff']
with contextlib.redirect_stdout(io.StringIO()): exec(open('trace/match.py').read())
R = [int(x, 16) for x in args[1].split(',')]; Kk = args[2].split(','); C = collections.OrderedDict()
for (n, r), h in zip(V, X):
    t = tuple('-' if r.get(a) is None else '%x' % r[a] for a in R), tuple(h.get(k) for k in Kk); C.setdefault(t, [0, n]); C[t][0] += 1
print(R and args[1], '|', args[2])
for (a, b), (c, n) in list(sorted(C.items(), key=lambda z: str(z[0][1])))[:int(args[3]) if len(args) > 3 else 40]: print(' '.join(a), '|', *b, f'  x{c} {n}')
