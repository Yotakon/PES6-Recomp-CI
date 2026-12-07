# Overlays de PES 6 PSP (ULES00476)

Generado por `tools/extraer_overlays.py`. Los bytes de los modulos
no se versionan; este resumen solo tiene direcciones y metricas.

## Contenedor `over.afs`

- 36 modulos `MWo3` reales en el fichero; el 37 declarado por el
  EBOOT (`area4_dummy`, id 0x23) no tiene payload: es un alias de
  `ime.ovl`, que carga en la misma ventana (`0x090FD800`).
- Cabecera de 0x80 B por modulo: id, carga, tamanos de texto/datos/bss,
  fin y nombre. Texto en `load`, datos en `load + text + 0x40`.
- Varios overlays comparten direccion de carga; no coexisten. El mapa
  de funciones y el dispatch deben ir por modulo, no por direccion.

## Modulos

| id | overlay | carga | texto | datos | bss | tipo | funciones |
 insns | cob. | jal | main | main fn |
| ---: | --- | ---: | ---: | ---: | ---: | --- | ---: | ---: |
 ---: | ---: | ---: | ---: |
| 1 | `memorycard.ovl` | `0x08AA6000` | 80364 | 6868 | 12800 | codigo | 395 | 19378 | 96.5% | 1910/1910 | 7 | 4 |
| 2 | `gameanime2_dummy.ovl` | `0x08AA6000` | 64 | 0 | 1505280 | datos+heap | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 3 | `leagueWork.ovl` | `0x08C16000` | 64 | 128 | 782848 | datos+heap | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 4 | `netlib.ovl` | `0x08C16000` | 306504 | 12536 | 147328 | codigo | 1490 | 74241 | 96.9% | 5358/5358 | 100 | 81 |
| 5 | `training_explanation.ovl` | `0x08C16000` | 2880 | 19328 | 768 | codigo | 39 | 696 | 96.7% | 71/71 | 5 | 0 |
| 6 | `training_challenge.ovl` | `0x08C16000` | 145728 | 6656 | 384 | codigo | 525 | 34785 | 95.5% | 1882/1904 | 55 | 8 |
| 7 | `training_situation.ovl` | `0x08C16000` | 64928 | 14624 | 1152 | codigo | 401 | 15679 | 96.6% | 650/651 | 39 | 4 |
| 8 | `select1.ovl` | `0x08CD5800` | 102644 | 38092 | 41088 | codigo | 290 | 25116 | 97.9% | 2494/2494 | 84 | 50 |
| 9 | `formation.ovl` | `0x08CD5800` | 229052 | 9348 | 30592 | codigo | 896 | 56160 | 98.1% | 5054/5054 | 110 | 51 |
| 10 | `enter.ovl` | `0x08D17800` | 64 | 0 | 0 | datos | 0 | 0 | 0.0% | 0/0 | 1 | 0 |
| 11 | `title.ovl` | `0x08D17800` | 4248 | 1064 | 384 | codigo | 16 | 1032 | 97.2% | 96/96 | 8 | 7 |
| 12 | `bootset.ovl` | `0x08D17800` | 14980 | 1340 | 4736 | codigo | 135 | 3628 | 96.9% | 341/341 | 12 | 2 |
| 13 | `result.ovl` | `0x08D17800` | 156956 | 9124 | 12800 | codigo | 627 | 38555 | 98.3% | 3314/3314 | 39 | 11 |
| 14 | `ending.ovl` | `0x08D17800` | 45104 | 26512 | 2944 | codigo | 219 | 11006 | 97.6% | 624/624 | 35 | 3 |
| 15 | `training_free.ovl` | `0x08D17800` | 216784 | 8048 | 128 | codigo | 508 | 51770 | 95.5% | 2547/2563 | 41 | 15 |
| 16 | `mc_conv.ovl` | `0x08D17800` | 14928 | 1136 | 256 | codigo | 65 | 3481 | 93.3% | 263/263 | 12 | 2 |
| 17 | `game.ovl` | `0x08D4E800` | 3450424 | 106888 | 98944 | codigo | 9308 | 791164 | 91.7% | 46076/50618 | 539 | 379 |
| 18 | `league_common.ovl` | `0x08D4E800` | 531136 | 35328 | 796544 | codigo | 3102 | 122999 | 92.6% | 11241/11288 | 123 | 22 |
| 19 | `select.ovl` | `0x08D4E800` | 181600 | 32224 | 35456 | codigo | 484 | 45035 | 99.2% | 4155/4155 | 24 | 12 |
| 20 | `defaultdataset.ovl` | `0x08D4E800` | 6368 | 626016 | 285184 | codigo | 21 | 1553 | 97.6% | 170/170 | 2 | 2 |
| 21 | `lobby.ovl` | `0x08D4E800` | 78312 | 3416 | 176256 | codigo | 266 | 19246 | 98.3% | 2210/2210 | 21 | 1 |
| 22 | `leaguecup.ovl` | `0x08E9B800` | 319444 | 10732 | 63744 | codigo | 1276 | 78507 | 98.3% | 9542/9542 | 16 | 3 |
| 23 | `masterleague.ovl` | `0x08E9B800` | 447660 | 34964 | 34432 | codigo | 2462 | 109775 | 98.1% | 10900/10900 | 18 | 2 |
| 24 | `connect.ovl` | `0x08E9B800` | 64 | 0 | 0 | datos | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 25 | `edit.ovl` | `0x08F1A000` | 478428 | 677476 | 197376 | codigo | 2259 | 116816 | 97.7% | 12108/12108 | 32 | 2 |
| 26 | `https.ovl` | `0x08F1A000` | 64 | 0 | 0 | datos | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 27 | `training_common.ovl` | `0x090CB800` | 175284 | 22156 | 5504 | codigo | 1322 | 41601 | 94.9% | 5316/5331 | 26 | 18 |
| 28 | `realcondition.ovl` | `0x090CB800` | 64 | 0 | 0 | datos | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 29 | `realconditionE.ovl` | `0x090CB800` | 64 | 0 | 0 | datos | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 30 | `realconditionF.ovl` | `0x090CB800` | 64 | 0 | 0 | datos | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 31 | `realconditionG.ovl` | `0x090CB800` | 64 | 0 | 0 | datos | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 32 | `realconditionI.ovl` | `0x090CB800` | 64 | 0 | 0 | datos | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 33 | `realconditionS.ovl` | `0x090CB800` | 64 | 0 | 0 | datos | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 34 | `ime.ovl` | `0x090FD800` | 5824 | 128 | 640 | codigo | 37 | 1352 | 92.9% | 94/95 | 11 | 8 |
| 35 | `area4_dummy` | `0x090FD800` | 0 | 0 | 0 | ausente | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 36 | `dlheaparea.ovl` | `0x09116800` | 64 | 0 | 11487232 | datos+heap | 0 | 0 | 0.0% | 0/0 | 0 | 0 |
| 37 | `filelist.ovl` | `0x09C0B800` | 64 | 256 | 128 | datos | 0 | 0 | 0.0% | 0/0 | 0 | 0 |

## Totales

- Modulos: 36 presentes + 1 ausente(s).
- Texto: 7060412 B (1765103 instrucciones); datos: 1704388 B; bss: 15724928 B.
- Funciones heuristicas: 26143; instrucciones cubiertas: 1663575 (94.2%).
- `jal` dentro de funciones de overlays: 126416 (de 131060 `jal` en todo el texto, el resto son datos/tablas). Locales 61995, al ELF principal 49767, a stubs 273, a texto de otro overlay 14380, sospechosos 1.
- `jal` del EBOOT fuera de `.text`/stubs: 834 destinos, de ellos 454 desde el corpus AOT. 834 caen en texto de overlay y 667 coinciden con una funcion descubierta.
- De los destinos llamados desde AOT, 362 tienen funcion conocida en algun overlay.
- Correccion: las 435 de `ESTADO.md` son sitios de llamada indirecta de `psp_analyze`, no destinos `jal`; el total real depende de si se cuenta todo `.text` o solo el corpus AOT.

## Destinos de `jal` del EBOOT en overlays

Solo se cuentan destinos fuera de `.text`/stubs. `candidatos` son
los overlays cuya ventana contiene la direccion; como comparten
base, hay que resolver con el modulo activo. `aot` indica cuantas
llamadas salen del corpus AOT actual (las que bloquean el port).

| destino | veces | aot | candidatos | funcion | zona |
| ---: | ---: | ---: | --- | --- | --- |
| `0x08AAC268` | 2 | 0 | memorycard.ovl,gameanime2_dummy.ovl | - | bss,texto |
| `0x08AAC2B0` | 2 | 0 | memorycard.ovl,gameanime2_dummy.ovl | memorycard.ovl | bss,texto |
| `0x08AAE2E0` | 1 | 1 | memorycard.ovl,gameanime2_dummy.ovl | memorycard.ovl | bss,texto |
| `0x08AB4470` | 1 | 1 | memorycard.ovl,gameanime2_dummy.ovl | - | bss,texto |
| `0x08AB4AB8` | 1 | 0 | memorycard.ovl,gameanime2_dummy.ovl | - | bss,texto |
| `0x08AB6110` | 1 | 1 | memorycard.ovl,gameanime2_dummy.ovl | memorycard.ovl | bss,texto |
| `0x08AB61A8` | 1 | 1 | memorycard.ovl,gameanime2_dummy.ovl | memorycard.ovl | bss,texto |
| `0x08C160F0` | 8 | 2 | leagueWork.ovl,netlib.ovl,training_explanation.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | datos,texto |
| `0x08C16100` | 6 | 1 | leagueWork.ovl,netlib.ovl,training_explanation.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl,training_situation.ovl | datos,texto |
| `0x08C16110` | 1 | 1 | leagueWork.ovl,netlib.ovl,training_explanation.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | datos,texto |
| `0x08C161F8` | 5 | 4 | leagueWork.ovl,netlib.ovl,training_explanation.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C16648` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_explanation.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1B4C0` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_explanation.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,datos,texto |
| `0x08C1B750` | 2 | 1 | leagueWork.ovl,netlib.ovl,training_explanation.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1B8C8` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_explanation.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1CB40` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | - | bss,texto |
| `0x08C1CB50` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1CB68` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | training_situation.ovl | bss,texto |
| `0x08C1CBB0` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1CBD0` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | training_situation.ovl | bss,texto |
| `0x08C1E438` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1F558` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl,training_situation.ovl | bss,texto |
| `0x08C1F608` | 1 | 1 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | training_challenge.ovl | bss,texto |
| `0x08C1F880` | 5 | 1 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1FB10` | 3 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1FC88` | 1 | 1 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1FD60` | 1 | 1 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C1FE30` | 7 | 2 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C22B50` | 1 | 1 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | training_challenge.ovl | bss,texto |
| `0x08C23B48` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23B80` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23BB8` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23BF0` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23C28` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23C68` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23CA8` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23CE8` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23D28` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23D60` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23DA8` | 1 | 1 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C23FD8` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C245C8` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C24730` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | - | bss,texto |
| `0x08C24758` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl,training_challenge.ovl | bss,texto |
| `0x08C25068` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C251C0` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,texto |
| `0x08C26840` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,datos,texto |
| `0x08C26878` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | - | bss,datos,texto |
| `0x08C27D68` | 34 | 5 | leagueWork.ovl,netlib.ovl,training_challenge.ovl,training_situation.ovl | netlib.ovl | bss,datos,texto |
| `0x08C2ACB0` | 2 | 2 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,texto |
| `0x08C2F7F8` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | training_challenge.ovl | bss,texto |
| `0x08C309A0` | 1 | 1 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,texto |
| `0x08C33450` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | training_challenge.ovl | bss,texto |
| `0x08C34A60` | 2 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,texto |
| `0x08C36818` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,texto |
| `0x08C36838` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,texto |
| `0x08C36858` | 1 | 1 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,texto |
| `0x08C36878` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,texto |
| `0x08C37060` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | training_challenge.ovl | bss,texto |
| `0x08C37EE8` | 1 | 1 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,texto |
| `0x08C38AA8` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | training_challenge.ovl | bss,texto |
| `0x08C38B48` | 1 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | training_challenge.ovl | bss,texto |
| `0x08C3A8F8` | 3 | 0 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,datos,texto |
| `0x08C3B138` | 15 | 2 | leagueWork.ovl,netlib.ovl,training_challenge.ovl | netlib.ovl | bss,datos,texto |
| `0x08C3BB70` | 6 | 6 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C3BE50` | 2 | 0 | leagueWork.ovl,netlib.ovl | - | bss,texto |
| `0x08C3DC78` | 4 | 0 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C3DCA8` | 5 | 1 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C3DCE0` | 1 | 0 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C3E3F8` | 3 | 0 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C3E970` | 17 | 1 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C42E18` | 1 | 1 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C42E60` | 3 | 1 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C43010` | 1 | 0 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C43138` | 3 | 0 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C43438` | 1 | 1 | leagueWork.ovl,netlib.ovl | - | bss,texto |
| `0x08C434D0` | 1 | 1 | leagueWork.ovl,netlib.ovl | - | bss,texto |
| `0x08C43630` | 2 | 0 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C43640` | 1 | 0 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| `0x08C44C10` | 5 | 4 | leagueWork.ovl,netlib.ovl | netlib.ovl | bss,texto |
| ... | | | (754 mas en `main_a_ovl.csv`) | | |

## Metodo

- Funciones: semillas `jal`, punteros en `.data`, pares `lui/addiu`
  y prologos `addiu sp,sp,-N`; desensamblado con capstone hasta
  terminador (`jr $ra`, `j`, `jr`) sin invadir otra semilla.
- Un modulo cuyo texto empieza por 0 o por un puntero se trata como
  stub/datos: no se siembra la direccion de carga como funcion.
- Cobertura por debajo del 100%% en modulos con datos embebidos o
  tablas de salto: igual que en el ELF principal, hay huecos.
