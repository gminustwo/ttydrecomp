"""Names and sums a LARECOMP_SAMPLE profile (runtime/sampleprof.c): samples.py <samples.txt> <program> [top] [focus]

Each line of the profile is one sample: where the graphics thread was, then its callers (';'). The program's own
frames (exe+0x<offset>) are named with llvm-symbolizer; the game's functions (f_<addr>) and libraries stay as they are.
Prints: the share of each group (where it was), the functions it was in (self), library time by the first caller of
ours, and the time spent under each of our functions (inclusive). With focus (a substring of a name): only samples
with that function on their stack.
"""
import collections
import shutil
import subprocess
import sys


def image_base(program):
    with open(program, 'rb') as f:
        head = f.read(2)
    if head != b'MZ':
        return 0  # (ELF, position-independent: offsets are addresses)
    tool = shutil.which('llvm-objdump') or r'C:\msys64\clang64\bin\llvm-objdump.exe'
    for line in subprocess.run([tool, '-p', program], capture_output=True, text=True).stdout.splitlines():
        if line.strip().startswith('ImageBase'):
            return int(line.split()[1], 16)
    return 0x140000000


def symbolize(program, offsets):
    base = image_base(program)
    sym = shutil.which('llvm-symbolizer') or r'C:\msys64\clang64\bin\llvm-symbolizer.exe'
    addrs = [hex(base + int(o, 16)) for o in offsets]
    out = subprocess.run([sym, '--obj=' + program, '--functions=linkage', '--inlining=false', '--output-style=GNU'],
                         input='\n'.join(addrs) + '\n', capture_output=True, text=True).stdout.splitlines()
    names = {}
    for i, o in enumerate(offsets):
        fn = out[2 * i] if 2 * i < len(out) else '??'
        names[o] = fn
    return names


def main():
    path, program = sys.argv[1], sys.argv[2]
    top = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    focus = sys.argv[4] if len(sys.argv) > 4 else None
    stacks = [line.rstrip('\n').split(';') for line in open(path, encoding='utf-8') if not line.startswith('#')]
    offs = sorted({fr[4:] for st in stacks for fr in st if fr.startswith('exe+')})
    names = symbolize(program, offs) if offs else {}

    def nm(fr):
        return names.get(fr[4:], fr) if fr.startswith('exe+') else fr

    def own(fr):
        return fr.startswith('exe+') or fr.startswith('f_')

    if focus:
        stacks = [st for st in stacks if any(focus in nm(fr) for fr in st)]
    total = len(stacks) or 1
    groups, self_, bycaller, incl = (collections.Counter() for _ in range(4))
    for st in stacks:
        leaf = st[0]
        groups['game code' if leaf.startswith('f_') else 'program' if leaf.startswith('exe+') else
               'library ' + leaf.split('!')[0]] += 1
        self_[nm(leaf)] += 1
        if not own(leaf):
            caller = next((nm(fr) for fr in st[1:] if own(fr)), '?')
            bycaller[f'{leaf}  <-  {caller}'] += 1
        for fr in {nm(fr) for fr in st if own(fr)}:
            incl[fr] += 1
    print(f'{total} samples' + (f' with {focus} on the stack' if focus else ''))
    print('-- where it was, by group')
    for g, c in groups.most_common(20):
        print(f'{100 * c / total:6.2f}%  {c:7d}  {g}')
    print('-- self, by function')
    for n, c in self_.most_common(top):
        print(f'{100 * c / total:6.2f}%  {c:7d}  {n}')
    print('-- library time, by the first caller of ours')
    for n, c in bycaller.most_common(top):
        print(f'{100 * c / total:6.2f}%  {c:7d}  {n}')
    print('-- inclusive (on the stack), the program and the game')
    for n, c in incl.most_common(top):
        print(f'{100 * c / total:6.2f}%  {c:7d}  {n}')


main()
