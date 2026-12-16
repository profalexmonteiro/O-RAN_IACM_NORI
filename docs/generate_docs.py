#!/usr/bin/env python3
"""
Gera a documentação de referência do O-RAN_CMF_NORI em HTML navegável e em
Markdown versionável, a partir dos comentários do próprio código.

Fontes documentadas
  - Go:     ric-plt-conflictmgr/ (Conflict Manager). As páginas de cada pacote
            são produzidas por ric-plt-conflictmgr/docs/tools/godocgen (go/doc + go/doc/comment),
            que o docs/generate_docs.sh executa antes deste script; aqui elas
            só são embrulhadas no modelo HTML comum e indexadas.
  - Python: compute_results.py e os xApps MLB/MRO (xapp-*/src/*.py), lidos
            com o módulo ast, sem importar nada (os xApps dependem do
            xapp-frame e do RMR, que não precisam estar instalados).
  - C++:    nori-cmf/examples/nori-cmf.cc (modelo analítico) e
            nori-cmf-5gLena.cc (pilha 5G-LENA), os cenários ns-3, lidos por
            um extrator simples de comentários no estilo Doxygen (///, //!<,
            blocos /** ... */ e as réguas "// ----" de seção).

Saída (docs/api/)
  index.md, index.html            índice geral
  go/<pacote>.md, .html           um arquivo por pacote Go
  python/<modulo>.md, .html       um arquivo por módulo Python
  cpp/<arquivo>.md, .html         um arquivo por fonte C++
  style.css                       estilo comum das páginas HTML

Uso:
  docs/generate_docs.sh           (recomendado: gera também a parte Go)
  python3 docs/generate_docs.py [--root DIR] [--out DIR]

Só a biblioteca padrão do Python 3.8+ é necessária.
"""

import argparse
import ast
import html
import json
import os
import re
import sys
import unicodedata

# ---------------------------------------------------------------------------
# Modelo de documento
#
# Cada página é montada como uma lista de blocos simples e depois renderizada
# duas vezes, em Markdown e em HTML. Assim as duas saídas têm sempre as mesmas
# seções, na mesma ordem, sem depender de um conversor externo.
#
#   ("h", nível, âncora, texto)   título
#   ("p", texto)                  parágrafo (aceita `código`, **negrito**, URLs)
#   ("ul", [itens])               lista
#   ("pre", texto)                texto pré-formatado
#   ("code", linguagem, fonte)    bloco de código
#   ("table", cabeçalho, linhas)  tabela
#   ("raw_html", html, md)        fragmento já pronto (páginas Go)
# ---------------------------------------------------------------------------

_URL_RE = re.compile(r"(https?://[^\s)<>\]]+[^\s)<>\].,;:])")
_CODE_RE = re.compile(r"`([^`]+)`")
_BOLD_RE = re.compile(r"\*\*([^*]+)\*\*")


def inline_html(text):
    """Converte a marcação inline mínima para HTML, escapando o resto."""
    parts = []
    # Trechos entre crases não recebem outras transformações.
    for i, chunk in enumerate(_CODE_RE.split(text)):
        if i % 2:
            parts.append("<code>%s</code>" % html.escape(chunk))
            continue
        chunk = html.escape(chunk, quote=False)
        chunk = _BOLD_RE.sub(r"<strong>\1</strong>", chunk)
        chunk = _URL_RE.sub(r'<a href="\1">\1</a>', chunk)
        parts.append(chunk)
    return "".join(parts)


def inline_md(text):
    """Markdown já é a marcação de origem; só transforma URLs nuas em links."""
    out = []
    for i, chunk in enumerate(_CODE_RE.split(text)):
        if i % 2:
            out.append("`%s`" % chunk)
        else:
            out.append(_URL_RE.sub(r"<\1>", chunk))
    return "".join(out)


def slug(text):
    """Âncora estável e legível a partir de um título."""
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    s = re.sub(r"[^A-Za-z0-9_.:-]+", "-", text.strip()).strip("-")
    return s or "secao"


def render_md(blocks):
    out = []
    for b in blocks:
        kind = b[0]
        if kind == "h":
            _, level, anchor, text = b
            out.append('%s <a id="%s"></a>%s\n' % ("#" * level, anchor, text))
        elif kind == "p":
            out.append(inline_md(b[1]) + "\n")
        elif kind == "ul":
            out.append("\n".join("- " + inline_md(i) for i in b[1]) + "\n")
        elif kind == "pre":
            out.append("```text\n%s\n```\n" % b[1])
        elif kind == "code":
            out.append("```%s\n%s\n```\n" % (b[1], b[2]))
        elif kind == "table":
            _, head, rows = b
            esc = lambda c: inline_md(str(c)).replace("|", "\\|")
            lines = ["| " + " | ".join(head) + " |", "|" + "---|" * len(head)]
            lines += ["| " + " | ".join(esc(c) for c in r) + " |" for r in rows]
            out.append("\n".join(lines) + "\n")
        elif kind == "raw_html":
            out.append(b[2])
    return "\n".join(out)


def render_html(blocks):
    out = []
    for b in blocks:
        kind = b[0]
        if kind == "h":
            _, level, anchor, text = b
            out.append('<h%d id="%s">%s</h%d>' % (level, html.escape(anchor), html.escape(text), level))
        elif kind == "p":
            out.append("<p>%s</p>" % inline_html(b[1]))
        elif kind == "ul":
            out.append("<ul>%s</ul>" % "".join("<li>%s</li>" % inline_html(i) for i in b[1]))
        elif kind == "pre":
            out.append("<pre>%s</pre>" % html.escape(b[1]))
        elif kind == "code":
            out.append('<pre><code class="%s">%s</code></pre>' % (b[1], html.escape(b[2])))
        elif kind == "table":
            _, head, rows = b
            th = "".join("<th>%s</th>" % html.escape(h) for h in head)
            trs = "".join("<tr>%s</tr>" % "".join("<td>%s</td>" % inline_html(str(c)) for c in r) for r in rows)
            out.append("<table><thead><tr>%s</tr></thead><tbody>%s</tbody></table>" % (th, trs))
        elif kind == "raw_html":
            out.append(b[1])
    return "\n".join(out)


PAGE = """<!DOCTYPE html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title} · O-RAN_CMF_NORI</title>
<link rel="stylesheet" href="{css}">
</head>
<body>
<header><a href="{home}">O-RAN_CMF_NORI · documentação de referência</a></header>
<main>
{body}
</main>
<footer>Gerado por <code>docs/generate_docs.sh</code> a partir dos comentários do código. Não edite à mão.</footer>
</body>
</html>
"""

CSS = """:root { color-scheme: light dark; --fg:#1d1f23; --bg:#fff; --mut:#5c6370; --line:#d8dce3; --code:#f4f5f7; --link:#0b5cad; }
@media (prefers-color-scheme: dark) { :root { --fg:#e3e5e8; --bg:#16181c; --mut:#9aa0aa; --line:#30343b; --code:#1f2228; --link:#6cb0f5; } }
* { box-sizing: border-box; }
body { margin:0; font:16px/1.6 system-ui, -apple-system, "Segoe UI", Roboto, sans-serif; color:var(--fg); background:var(--bg); }
header, footer { padding:.75rem 1.5rem; border-bottom:1px solid var(--line); font-size:.9rem; }
footer { border-top:1px solid var(--line); border-bottom:0; color:var(--mut); }
header a { color:var(--fg); font-weight:600; text-decoration:none; }
main { max-width:60rem; margin:0 auto; padding:1rem 1.5rem 3rem; }
h1 { font-size:1.8rem; margin:1.5rem 0 .5rem; }
h2 { font-size:1.35rem; margin:2.2rem 0 .6rem; padding-bottom:.25rem; border-bottom:1px solid var(--line); }
h3 { font-size:1.1rem; margin:1.8rem 0 .4rem; }
h4 { font-size:1rem; margin:1.4rem 0 .3rem; }
a { color:var(--link); }
code { font:.88em/1.45 ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; background:var(--code); padding:.1em .3em; border-radius:4px; }
pre { background:var(--code); padding:.8rem 1rem; border-radius:6px; overflow-x:auto; }
pre code { padding:0; background:none; }
table { border-collapse:collapse; width:100%; margin:1rem 0; font-size:.93rem; }
th, td { border:1px solid var(--line); padding:.35rem .6rem; text-align:left; vertical-align:top; }
nav.toc { font-size:.9rem; color:var(--mut); margin:.5rem 0 1rem; }
.files { color:var(--mut); font-size:.9rem; }
"""


def write_page(out_dir, base, title, blocks, depth):
    """Grava <base>.md e <base>.html; depth é a distância até docs/api/."""
    up = "../" * depth
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, base + ".md"), "w") as f:
        f.write(render_md(blocks))
    with open(os.path.join(out_dir, base + ".html"), "w") as f:
        f.write(PAGE.format(title=html.escape(title), css=up + "style.css", home=up + "index.html",
                            body=render_html(blocks)))


def text_blocks(text):
    """Converte um texto de comentário/docstring em blocos.

    Regras: linhas em branco separam parágrafos; linhas iniciadas por "- " ou
    "* " formam listas; linhas com recuo maior que o do parágrafo (tabelas,
    exemplos de uso) viram texto pré-formatado.
    """
    lines = text.expandtabs().split("\n")
    # Remove o recuo comum (as docstrings chegam com o recuo do código).
    ind = [len(l) - len(l.lstrip()) for l in lines[1:] if l.strip()]
    common = min(ind) if ind else 0
    lines = [lines[0].strip()] + [l[common:] for l in lines[1:]]

    blocks, para, items, pre = [], [], [], []

    def flush():
        if para:
            blocks.append(("p", " ".join(para)))
            para.clear()
        if items:
            blocks.append(("ul", list(items)))
            items.clear()
        if pre:
            blocks.append(("pre", "\n".join(pre).rstrip()))
            pre.clear()

    for line in lines:
        stripped = line.strip()
        if not stripped:
            if not pre:
                flush()
            else:
                pre.append("")
            continue
        indent = len(line) - len(line.lstrip())
        if re.match(r"[-*] ", stripped) and indent < 4:
            if para or pre:
                flush()
            items.append(stripped[2:].strip())
        elif items and indent >= 2 and not pre:
            items[-1] += " " + stripped  # continuação do item da lista
        elif indent >= 2 or pre and indent > 0:
            if para or items:
                flush()
            pre.append(line)
        else:
            if pre or items:
                flush()
            para.append(stripped)
    flush()
    return blocks


# ---------------------------------------------------------------------------
# Python
# ---------------------------------------------------------------------------


def _comment_above(src_lines, lineno):
    """Bloco de comentários '#' imediatamente acima da linha lineno (1-based),
    sem as linhas de régua '# ----'."""
    out = []
    i = lineno - 2
    while i >= 0 and src_lines[i].strip().startswith("#"):
        out.append(src_lines[i].strip()[1:].strip())
        i -= 1
    out.reverse()
    return "\n".join(l for l in out if not re.match(r"^-{5,}", l)).strip()


def _signature(src_lines, node):
    """Cabeçalho 'def ...:' / 'class ...:' copiado do fonte (Python 3.8 não
    tem ast.unparse)."""
    first = node.decorator_list[0].lineno if node.decorator_list else node.lineno
    last = node.body[0].lineno - 1
    # Docstring na mesma linha do def não existe neste código, mas protege.
    last = max(last, node.lineno)
    sig = "\n".join(l.rstrip() for l in src_lines[first - 1:last]).rstrip()
    # Remove comentários de seção que estejam entre o def e o corpo.
    return re.sub(r"\n\s*#.*$", "", sig)


def python_page(path, rel):
    src = open(path).read()
    src_lines = src.split("\n")
    tree = ast.parse(src)
    title = "Módulo Python %s" % rel
    blocks = [("h", 1, "topo", title), ("p", "Arquivo `%s`." % rel)]

    doc = ast.get_docstring(tree)
    if doc:
        blocks.append(("h", 2, "visao-geral", "Visão geral"))
        blocks += text_blocks(doc)

    consts, funcs, classes = [], [], []
    for node in tree.body:
        if isinstance(node, (ast.Assign, ast.AnnAssign)):
            targets = node.targets if isinstance(node, ast.Assign) else [node.target]
            names = [t.id for t in targets if isinstance(t, ast.Name)]
            if names and all(n.isupper() or n.startswith("_") and n[1:].isupper() for n in names):
                consts.append((names[0], node))
        elif isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            funcs.append(node)
        elif isinstance(node, ast.ClassDef):
            classes.append(node)

    toc = ["[%s](#%s)" % (n.name, n.name) for n in classes + funcs]
    if toc:
        blocks.append(("p", "**Sumário:** " + " · ".join(toc)))

    if consts:
        blocks.append(("h", 2, "constantes", "Constantes"))
        for name, node in consts:
            # Linhas inteiras, para manter o comentário no fim da linha.
            seg = "\n".join(src_lines[node.lineno - 1:node.end_lineno])
            blocks.append(("h", 3, name, name))
            blocks.append(("code", "python", seg))
            note = _comment_above(src_lines, node.lineno)
            if note:
                blocks += text_blocks(note)

    def add_func(node, level, prefix=""):
        anchor = prefix + node.name
        blocks.append(("h", level, anchor, anchor + "()"))
        blocks.append(("code", "python", _signature(src_lines, node)))
        note = _comment_above(src_lines, node.decorator_list[0].lineno if node.decorator_list else node.lineno)
        d = ast.get_docstring(node)
        if note and not re.match(r"^-{3,}|^[A-ZÀ-Ú ]{6,}$", note):
            blocks.extend(text_blocks(note))
        if d:
            blocks.extend(text_blocks(d))
        elif not note:
            blocks.append(("p", "_(sem documentação)_"))

    if classes:
        blocks.append(("h", 2, "classes", "Classes"))
    for cls in classes:
        blocks.append(("h", 3, cls.name, "class " + cls.name))
        d = ast.get_docstring(cls)
        if d:
            blocks += text_blocks(d)
        # Os comentários "# ------------------ NOME" separam grupos de métodos.
        for item in cls.body:
            if not isinstance(item, (ast.FunctionDef, ast.AsyncFunctionDef)):
                continue
            i = item.lineno - 2
            while i >= 0 and not src_lines[i].strip():
                i -= 1
            m = re.match(r"\s*#\s*-{5,}\s*(.+?)\s*$", src_lines[i]) if i >= 0 else None
            if m:
                blocks.append(("h", 4, slug(cls.name + "-" + m.group(1)), m.group(1).capitalize()))
            add_func(item, 5, cls.name + ".")

    if funcs:
        blocks.append(("h", 2, "funcoes", "Funções"))
        for fn in funcs:
            add_func(fn, 3)
    return title, blocks


# ---------------------------------------------------------------------------
# C++
# ---------------------------------------------------------------------------

_STR_RE = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])\'')


def _code_only(line):
    """Linha sem literais de texto e sem comentário '//', para contar chaves."""
    return _STR_RE.sub('""', line).split("//", 1)[0]


def cpp_page(path, rel):
    lines = open(path).read().split("\n")
    title = "Fonte C++ %s" % rel
    blocks = [("h", 1, "topo", title), ("p", "Arquivo `%s`." % rel)]

    # 1) Bloco /** ... */ do cabeçalho: visão geral do arquivo.
    i = 0
    while i < len(lines) and "/**" not in lines[i]:
        i += 1
    header = []
    if i < len(lines):
        i += 1
        while i < len(lines) and "*/" not in lines[i]:
            header.append(re.sub(r"^\s*\*\s?", "", lines[i]))
            i += 1
    overview = [l for l in header if not re.match(r"@(ingroup|file)\b", l)]
    overview = [re.sub(r"^@brief\s+", "", l) for l in overview]
    if overview:
        blocks.append(("h", 2, "visao-geral", "Visão geral"))
        blocks += text_blocks("\n".join(overview))

    # 2) Opções de linha de comando (cmd.AddValue) de main().
    src = "\n".join(lines)
    opts = re.findall(r'cmd\.AddValue\(\s*"([^"]+)",\s*((?:"(?:\\.|[^"\\])*"\s*)+),\s*([^)]+)\)', src)
    if opts:
        rows = []
        for name, desc, var in opts:
            desc = "".join(re.findall(r'"((?:\\.|[^"\\])*)"', desc)).replace('\\"', '"')
            rows.append(("`--%s`" % name, desc, "`%s`" % " ".join(var.split())))
        blocks.append(("h", 2, "opcoes", "Opções de linha de comando"))
        cfg_type = re.search(r"^\s*(\w+)\s+cfg\s*;", src, re.M)
        blocks.append(("p", "Extraídas das chamadas `cmd.AddValue` de `main()`; as descrições são as do `--help`. "
                            "Os valores padrão estão em `%s`." % (cfg_type.group(1) if cfg_type else "main()")))
        blocks.append(("table", ["Opção", "Descrição", "Campo"], rows))

    # 3) Declarações do escopo do arquivo, agrupadas pelas réguas de seção
    #    "// ====" / "// ----" com o título na linha do meio.
    blocks.append(("h", 2, "declaracoes", "Declarações"))
    member_docs = {}   # "Classe::Metodo" -> comentário /// da declaração
    depth = 0          # profundidade de chaves fora do namespace anônimo
    pending = []       # comentários /// ou // logo acima da declaração
    j = i + 1
    while j < len(lines):
        line = lines[j]
        s = line.strip()

        # Régua de seção.
        if re.match(r"^// [=-]{20,}$", s) and j + 2 < len(lines) and re.match(r"^// [=-]{20,}$", lines[j + 2].strip()):
            heading = lines[j + 1].strip()[2:].strip()
            if depth <= 1 and heading:
                blocks.append(("h", 3, slug(heading), heading))
            j += 3
            # Texto introdutório logo após a régua ("//" seguido de parágrafo).
            intro = []
            while j < len(lines) and lines[j].strip().startswith("//"):
                intro.append(re.sub(r"^//+ ?", "", lines[j].strip()).rstrip())
                j += 1
            if any(intro):
                blocks += text_blocks("\n".join(intro).strip())
            pending = []
            continue

        if depth <= 1 and s.startswith("//"):
            pending.append(re.sub(r"^//[/!<]*\s?", "", s))
            j += 1
            continue
        if depth <= 1 and s.startswith("/**"):
            # Bloco Doxygen "/** ... */" acima da declaração. O recuo depois
            # do " * " é preservado: fórmulas e tabelas viram texto
            # pré-formatado.
            body, k = [], j
            while True:
                text = lines[k]
                end = "*/" in text
                text = text.split("*/", 1)[0]
                text = text.split("/**", 1)[1] if k == j else re.sub(r"^\s*\* ?", "", text)
                body.append(text.rstrip())
                if end:
                    break
                k += 1
            while body and not body[0].strip():
                body.pop(0)
            while body and not body[-1].strip():
                body.pop()
            pending = body
            j = k + 1
            continue
        if not s:
            if depth <= 1:
                pending = []
            j += 1
            continue

        at_top = depth <= 1 and not line.startswith((" ", "\t", "#", "}", "{"))
        m_type = re.match(r"^(struct|class|enum class)\s+(\w+)(?:\s+final)?(?:\s*:\s*[\w:<>,\s]+)?\s*$", s) if at_top else None
        m_func = re.match(r"^(~?[\w:]+)\(", s) if at_top else None
        m_const = re.match(r"^(constexpr|const)\s", s) if at_top else None

        if m_type:
            # Definição completa do tipo (até a chave de fechamento).
            start, d = j, 0
            while True:
                code = _code_only(lines[j])
                d += code.count("{") - code.count("}")
                if d == 0 and "}" in code:
                    break
                j += 1
            name = m_type.group(2)
            # Comentários /// das declarações de membros, para reaproveitar na
            # definição fora da classe (estilo comum: documenta-se o .h).
            doc = []
            for member in lines[start:j + 1]:
                ms = member.strip()
                if ms.startswith("///"):
                    doc.append(ms[3:].strip())
                    continue
                mm = re.match(r"(?:explicit\s+|virtual\s+|static\s+)*(?:[\w:<>,&*\s]+?\s+)?[&*]?(~?\w+)\(", ms)
                if doc and mm:
                    member_docs["%s::%s" % (name, mm.group(1))] = "\n".join(doc)
                if not ms.startswith("//"):
                    doc = []
            blocks.append(("h", 4, name, "%s %s" % (m_type.group(1), name)))
            if pending:
                blocks += text_blocks("\n".join(pending))
            blocks.append(("code", "cpp", "\n".join(lines[start:j + 1])))
            pending = []
            j += 1
            continue

        m_global = re.match(r"^(?:static\s+)?[\w:<>,\s]+?\s(g_\w+)\b[^(]*;$", s) if at_top else None
        if m_global:
            blocks.append(("h", 4, m_global.group(1), m_global.group(1)))
            if pending:
                blocks += text_blocks("\n".join(pending))
            blocks.append(("code", "cpp", line.rstrip()))
            pending = []
            j += 1
            continue

        if m_func and m_func.group(1) not in ("NS_LOG_COMPONENT_DEFINE", "NS_OBJECT_ENSURE_REGISTERED"):
            # Estilo GNU: o tipo de retorno fica na linha anterior.
            prev = lines[j - 1].strip() if j else ""
            ret = prev if prev and not prev.startswith(("//", "}", "{")) and not prev.endswith((";", "}")) else ""
            sig, k, par = [], j, 0
            while k < len(lines):
                code = _code_only(lines[k])
                sig.append(lines[k].rstrip())
                par += code.count("(") - code.count(")")
                if par <= 0:
                    break
                k += 1
            signature = ((ret + "\n") if ret else "") + "\n".join(sig)
            name = m_func.group(1)
            blocks.append(("h", 4, name, name + "()"))
            note = "\n".join(pending) or member_docs.get(name, "")
            if note:
                blocks += text_blocks(note)
            blocks.append(("code", "cpp", signature))
            pending = []
            # Pula o corpo da função sem documentá-lo.
            j = k
            d, opened = 0, False
            while j < len(lines):
                code = _code_only(lines[j])
                d += code.count("{") - code.count("}")
                opened = opened or "{" in code
                if opened and d <= 0:
                    break
                if not opened and code.rstrip().endswith(";"):
                    break
                j += 1
            j += 1
            continue

        if m_const:
            stmt = [line.rstrip()]
            while not _code_only(lines[j]).rstrip().endswith(";"):
                j += 1
                stmt.append(lines[j].rstrip())
            name = re.findall(r"(\w+)\s*(?:\{|=|\[)", " ".join(stmt))
            anchor = name[0] if name else slug(stmt[0])
            blocks.append(("h", 4, anchor, anchor))
            if pending:
                blocks += text_blocks("\n".join(pending))
            blocks.append(("code", "cpp", "\n".join(stmt)))
            pending = []
            j += 1
            continue

        # Tipo de retorno sozinho na linha (estilo GNU): o comentário acima
        # pertence à função da linha seguinte.
        if at_top and j + 1 < len(lines) and re.match(r"^(~?[\w:]+)\(", lines[j + 1]):
            j += 1
            continue

        # Qualquer outra linha só acompanha a profundidade de chaves (o
        # namespace anônimo conta como profundidade 1).
        code = _code_only(line)
        depth += code.count("{") - code.count("}")
        pending = []
        j += 1
    return title, blocks


# ---------------------------------------------------------------------------
# Go (páginas produzidas por ric-plt-conflictmgr/docs/tools/godocgen)
# ---------------------------------------------------------------------------


def go_pages(out):
    """Devolve a lista de pacotes Go para o índice. As páginas já saem
    completas (cabeçalho, CSS) do godocgen; aqui só se lê o packages.json."""
    meta = os.path.join(out, "go", "packages.json")
    if not os.path.exists(meta):
        print("aviso: %s não existe; rode docs/generate_docs.sh para incluir os pacotes Go" % meta,
              file=sys.stderr)
        return []
    with open(meta) as f:
        return json.load(f)


# ---------------------------------------------------------------------------
# Índice e main
# ---------------------------------------------------------------------------

PYTHON_SOURCES = [
    "compute_results.py",
    "xapp-MLB/src/custom_xapp.py",
    "xapp-MLB/src/main.py",
    "xapp-MRO/src/custom_xapp.py",
    "xapp-MRO/src/main.py",
]
CPP_SOURCES = ["nori-cmf/examples/nori-cmf.cc", "nori-cmf/examples/nori-cmf-5gLena.cc"]


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=os.path.dirname(here), help="raiz do repositório")
    ap.add_argument("--out", default=os.path.join(here, "api"), help="diretório de saída (padrão docs/api)")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    with open(os.path.join(args.out, "style.css"), "w") as f:
        f.write(CSS)

    rows_go = []
    for p in go_pages(args.out):
        rows_go.append(("[%s](go/%s.md)" % (p["import_path"], p["file"]), p["synopsis"]))

    rows_py = []
    for rel in PYTHON_SOURCES:
        path = os.path.join(args.root, rel)
        if not os.path.exists(path):
            continue
        base = rel.replace("/", "_").replace(".py", "")
        title, blocks = python_page(path, rel)
        write_page(os.path.join(args.out, "python"), base, title, blocks, 1)
        doc = ast.get_docstring(ast.parse(open(path).read())) or ""
        defs = [n for n in ast.parse(open(path).read()).body
                if isinstance(n, (ast.ClassDef, ast.FunctionDef))]
        for n in defs:
            if doc:
                break
            doc = ast.get_docstring(n) or ""
        rows_py.append(("[%s](python/%s.md)" % (rel, base), doc.strip().split("\n\n")[0].replace("\n", " ")))

    rows_cpp = []
    for rel in CPP_SOURCES:
        path = os.path.join(args.root, rel)
        if not os.path.exists(path):
            continue
        base = os.path.basename(rel).replace(".", "_")
        title, blocks = cpp_page(path, rel)
        write_page(os.path.join(args.out, "cpp"), base, title, blocks, 1)
        brief = re.search(r"@brief\s+(.+)", open(path).read())
        rows_cpp.append(("[%s](cpp/%s.md)" % (rel, base), brief.group(1) if brief else ""))

    idx = [
        ("h", 1, "topo", "O-RAN_CMF_NORI — documentação de referência"),
        ("p", "Referência gerada a partir dos comentários do código (em PT-BR). Para instalar e rodar o "
              "experimento, comece pelo `README.md` da raiz; para o cenário de rede, `nori-cmf/docs/nori-cmf.md`; "
              "para a API REST e os CSVs do Conflict Manager, `ric-plt-conflictmgr/README.md`."),
        ("p", "Para regenerar depois de mudar o código: `docs/generate_docs.sh`."),
    ]
    for title, rows, note in (
        ("Conflict Manager (Go, ric-plt-conflictmgr)", rows_go, "Componente CM da Near-RT RIC: o CMF de Adamczyk & Kliks."),
        ("xApps e análise (Python)", rows_py, "xApps MLB e MRO e o cálculo dos resultados da Fig. 6."),
        ("Cenário ns-3 (C++)", rows_cpp, "RAN simulada com 19 estações base, ligada à RIC pela interface E2."),
    ):
        if rows:
            idx.append(("h", 2, slug(title), title))
            idx.append(("p", note))
            idx.append(("table", ["Fonte", "Resumo"], rows))

    # Os links do índice apontam para .md; na versão HTML viram .html.
    with open(os.path.join(args.out, "index.md"), "w") as f:
        f.write(render_md(idx))
    body = re.sub(r'\[([^\]]+)\]\(([^)]+)\.md\)', r'<a href="\2.html">\1</a>', render_html(idx))
    with open(os.path.join(args.out, "index.html"), "w") as f:
        f.write(PAGE.format(title="Índice", css="style.css", home="index.html", body=body))
    print("documentação gerada em %s (%d Go, %d Python, %d C++)" % (args.out, len(rows_go), len(rows_py), len(rows_cpp)))


if __name__ == "__main__":
    main()
