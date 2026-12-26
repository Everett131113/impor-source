import re, sys
from docx import Document
from docx.shared import Pt
from docx.enum.text import WD_ALIGN_PARAGRAPH

SRC = r'C:\Users\41482\Desktop\Impor_Master_Files\Impor_From_Zero_to_Mastery\Impor从入门到精通-高亮版.md'
OUT = r'C:\Users\41482\Desktop\Impor_Master_Files\Impor_From_Zero_to_Mastery\Impor从入门到精通-高亮版.docx'

doc = Document()
st = doc.styles['Normal']
st.font.name = 'Microsoft YaHei'
st.font.size = Pt(10.5)

INLINE = re.compile(r'(\*\*.+?\*\*|`[^`]+`)')

def add_runs(p, text):
    for part in INLINE.split(text):
        if not part:
            continue
        if part.startswith('**') and part.endswith('**') and len(part) > 4:
            r = p.add_run(part[2:-2]); r.bold = True
        elif part.startswith('`') and part.endswith('`') and len(part) > 2:
            r = p.add_run(part[1:-1]); r.font.name = 'Consolas'; r.font.size = Pt(9.5)
        else:
            p.add_run(part)

def flush_table(rows):
    if not rows:
        return
    cells = [[c.strip() for c in r.strip().strip('|').split('|')] for r in rows]
    cells = [r for r in cells if not all(re.fullmatch(r'[-: ]*', c) for c in r)]
    if not cells:
        return
    n = max(len(r) for r in cells)
    t = doc.add_table(rows=0, cols=n)
    t.style = 'Table Grid'
    for r in cells:
        row = t.add_row().cells
        for i in range(n):
            row[i].text = ''
            p = row[i].paragraphs[0]
            add_runs(p, r[i] if i < len(r) else '')
            for run in p.runs:
                run.font.size = Pt(9)
    doc.add_paragraph()

lines = open(SRC, encoding='utf-8', errors='replace').read().splitlines()
i, tbl, code = 0, [], []
in_code = False

while i < len(lines):
    ln = lines[i]
    if ln.strip().startswith('```'):
        if in_code:
            p = doc.add_paragraph()
            p.paragraph_format.space_after = Pt(6)
            for k, cl in enumerate(code):
                r = p.add_run(cl)
                r.font.name = 'Consolas'; r.font.size = Pt(9)
                if k < len(code) - 1:
                    r.add_break()
            code, in_code = [], False
        else:
            in_code = True
        i += 1
        continue
    if in_code:
        code.append(ln); i += 1; continue

    if ln.strip().startswith('|'):
        tbl.append(ln); i += 1; continue
    if tbl:
        flush_table(tbl); tbl = []

    s = ln.strip()
    if not s:
        i += 1; continue
    m = re.match(r'^(#{1,6})\s+(.*)$', s)
    if m:
        lvl = min(len(m.group(1)), 4)
        doc.add_heading('', level=lvl)
        add_runs(doc.paragraphs[-1], m.group(2))
        i += 1; continue
    if re.fullmatch(r'(-{3,}|\*{3,})', s):
        doc.add_paragraph()
        i += 1; continue
    if s.startswith('>'):
        p = doc.add_paragraph(); p.paragraph_format.left_indent = Pt(18)
        add_runs(p, s.lstrip('> ').strip())
        i += 1; continue
    m = re.match(r'^(\s*)([-*+]|\d+\.)\s+(.*)$', ln)
    if m:
        p = doc.add_paragraph(style='List Bullet' if not m.group(2)[0].isdigit() else 'List Number')
        add_runs(p, m.group(3))
        i += 1; continue
    p = doc.add_paragraph()
    add_runs(p, s)
    i += 1

if tbl:
    flush_table(tbl)

doc.save(OUT)
print('OK', OUT, len(doc.paragraphs), 'paragraphs', len(doc.tables), 'tables')
