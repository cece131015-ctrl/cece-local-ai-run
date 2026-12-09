#!/usr/bin/env python3
# calcular (Python): evalúa con el árbol de la expresión, sin eval()
import ast, json, operator as op, sys
for f in (sys.stdin, sys.stdout):
    try: f.reconfigure(encoding="utf-8")
    except Exception: pass
OPS = {ast.Add: op.add, ast.Sub: op.sub, ast.Mult: op.mul, ast.Div: op.truediv, ast.Mod: op.mod, ast.Pow: op.pow,
       ast.USub: op.neg, ast.UAdd: op.pos}
def ev(n):
    if isinstance(n, ast.Expression): return ev(n.body)
    if isinstance(n, ast.Constant) and type(n.value) in (int, float): return n.value
    if isinstance(n, ast.BinOp) and type(n.op) in OPS:
        a, b = ev(n.left), ev(n.right)
        if isinstance(n.op, ast.Pow) and abs(b) > 1000: raise ValueError("potencia demasiado grande")
        return OPS[type(n.op)](a, b)
    if isinstance(n, ast.UnaryOp) and type(n.op) in OPS: return OPS[type(n.op)](ev(n.operand))
    raise ValueError("solo números y + - * / % ^ ( )")
entrada = sys.stdin.read()
try:
    x = str(json.loads(entrada).get("expresion", ""))
except Exception:
    x = entrada
try:
    if not x.strip(): raise ValueError("solo números y + - * / % ^ ( )")
    r = ev(ast.parse(x.replace(",", ".").replace("^", "**"), mode="eval"))
    print(int(r) if isinstance(r, float) and r.is_integer() and abs(r) < 1e15 else r)
except Exception as err:
    print("error:", err if isinstance(err, ValueError) and str(err) else "expresión mal escrita")
