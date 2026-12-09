#!/usr/bin/env python3
"""Verifica que el corpus AOT de overlays este COMPLETO y dentro del binario.

Compara tres fuentes independientes:

  --esperado  manifiesto derivado del `over.afs` (`--manifiesto-esperado`)
  --generado  `registro_overlays.json` que deja `generar_aot.sh`
  --dir       carpetas `<slug>/` con unidades y `registro_overlays.cpp`

y, con `--binario`, comprueba que el ejecutable arm64 contiene el simbolo
`ovl_<slug>_register` de cada modulo. Asi un cache incompleto o un modulo que
no se enlaza no pasa desapercibido.

Uso:
  verificar_aot.py --esperado esperado.json \
      --generado generated/registro_overlays.json --dir generated
  verificar_aot.py ... --binario build/pes6/pes6_native --minimo 23

Sale con 1 si algo no cuadra; imprime `[ovl] verificacion: N modulos ...`.
"""
import argparse
import glob
import json
import os
import sys


def _cargar(ruta):
    with open(ruta) as fh:
        return json.load(fh)


def main():
    ap = argparse.ArgumentParser(
        description="Verifica el corpus AOT de overlays de PES 6 PSP")
    ap.add_argument("--esperado", required=True,
                    help="JSON de --manifiesto-esperado (derivado del .afs)")
    ap.add_argument("--generado", required=True,
                    help="registro_overlays.json del corpus generado")
    ap.add_argument("--dir", required=True,
                    help="directorio profiles/pes6/overlays/generated")
    ap.add_argument("--binario", default=None,
                    help="ejecutable/so donde buscar los simbolos ovl_*_register")
    ap.add_argument("--minimo", type=int, default=0,
                    help="minimo de modulos AOT (suelo de seguridad)")
    a = ap.parse_args()

    esp = _cargar(a.esperado)
    gen = _cargar(a.generado)
    errores = []

    if gen.get("version", 1) < 2:
        errores.append("registro_overlays.json en formato viejo (sin "
                       "modulos_codigo/faltantes); regenera con generar_aot.sh")

    esperados = {m["slug"] for m in esp["modulos"]}
    generados = {m["slug"] for m in gen.get("overlays", [])}
    if not esperados:
        errores.append("el manifiesto esperado no tiene modulos con codigo")
    if esperados != generados:
        errores.append("difieren esperados/generados: faltan %s, sobran %s"
                       % (sorted(esperados - generados),
                          sorted(generados - esperados)))
    if gen.get("faltantes"):
        errores.append("el manifiesto declara faltantes: %s"
                       % ", ".join(gen["faltantes"]))
    if gen.get("generados") != gen.get("modulos_codigo"):
        errores.append("generados (%s) != modulos_codigo (%s)"
                       % (gen.get("generados"), gen.get("modulos_codigo")))
    if gen.get("modulos_codigo") != esp.get("modulos_codigo"):
        errores.append("modulos_codigo del cache (%s) != .afs (%s)"
                       % (gen.get("modulos_codigo"), esp.get("modulos_codigo")))
    if a.minimo and len(generados) < a.minimo:
        errores.append("solo %d modulos AOT (minimo %d)"
                       % (len(generados), a.minimo))

    unidades = 0
    for m in gen.get("overlays", []):
        carpeta = os.path.join(a.dir, m["slug"])
        units = glob.glob(os.path.join(carpeta, "generated_unit_*.cpp"))
        parts = glob.glob(os.path.join(carpeta, "generated_part_*.cpp"))
        if not units and not parts:
            errores.append("%s sin generated_unit_*.cpp ni generated_part_*.cpp"
                           % m["slug"])
        if not os.path.exists(os.path.join(carpeta,
                                           "generated_registry.cpp")):
            errores.append("%s sin generated_registry.cpp" % m["slug"])
        if units and m.get("unidades") != len(units):
            errores.append("%s declara %s unidades y tiene %d"
                           % (m["slug"], m.get("unidades"), len(units)))
        unidades += m.get("unidades", 0) if parts else len(units)

    cpp = os.path.join(a.dir, "registro_overlays.cpp")
    if not os.path.exists(cpp):
        errores.append("falta registro_overlays.cpp")
        texto = ""
    else:
        texto = open(cpp).read()
        ramas = texto.count("std::strcmp")
        if ramas != len(generados):
            errores.append("registro_overlays.cpp tiene %d ramas y hay %d "
                           "modulos" % (ramas, len(generados)))
        for slug in sorted(esperados):
            if "ovl_%s_register" % slug not in texto:
                errores.append("registro_overlays.cpp no registra %s" % slug)

    if a.binario:
        if not os.path.exists(a.binario):
            errores.append("no existe el binario %s" % a.binario)
        else:
            datos = open(a.binario, "rb").read()
            for slug in sorted(esperados):
                simbolo = ("ovl_%s_register" % slug).encode()
                if simbolo not in datos:
                    errores.append("el binario no incluye %s" % slug)

    if errores:
        for e in errores:
            print("[ovl] ERROR: %s" % e, file=sys.stderr)
        sys.exit(1)
    print("[ovl] verificacion OK: %d modulos AOT, %d unidades, %d esperados%s"
          % (len(generados), unidades, len(esperados),
             ", binario verificado" if a.binario else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
