# ozMaya - CLAUDE.md

Package rez frère d'ozSolver (Oz) : le côté Maya d'Oz. **Mêmes règles qu'ozSolver** — elles sont importées ci-dessous et
s'appliquent ici telles quelles, sauf les écarts listés dans « Spécifique à ozMaya ». Chemins de la machine et mémoire : le
fichier local non versionné `claude/rules/local.md`.

@../../ozSolver/dev/CLAUDE.md

@claude/rules/local.md

## Spécifique à ozMaya
- **Dossiers :** ce package est le dossier frère `../../ozMaya/dev` d'ozSolver (`../../ozSolver/dev`). Les chemins relatifs de
  la partie importée (`docs/`, `claude/rules/…`, `tools/oz_sim_harness/…`) désignent **ozSolver** ; `cpp/`, `python/oz_maya`,
  `scripts/`, `shelves/`, `icons/` désignent ce package (dans la partie importée, `cpp/maya/...` = `ozMaya/dev/cpp/...`).
- **Contenu :** `cpp/` (`femSolver.mll`, buildé contre le SDK installé du moteur : `<ozSolver>/lib/cmake/OzSolver`, jamais
  contre ses sources), `python/oz_maya` (rig builder et commandes, `scene_export`, UI, outils, shelf), `python/fem_solver` (shim des
  anciens noms, une version), `scripts/` (AE MEL), `shelves/`, `icons/`, `plug-ins/<maya>/`, `femSolver.mod`.
- **Une loi ou une collecte commune ne va jamais ici** : elle va dans OzSim.dll ou dans `oz` (ozSolver), réutilisée par tous les
  hôtes ; ozMaya ne fait que collecter les données Maya et réécrire le résultat.
- **Build :** `python cpp/build.py --maya-version 2026` puis `--maya-version 2023` (dossiers `cpp/build/build.<maya>`, installe
  `plug-ins/<maya>/femSolver.mll`). Après un changement du SDK du moteur, rebuilder les deux. Tests sans Maya :
  `python tools/run_tests.py` (`test_oz_draw_renderer`) ; tests Maya : le harnais et les scripts d'ozSolver avec
  `rez env maya-<v>_plugin maya_local-<v> ozSolver-dev ozMaya-dev -- mayapy ...`.
- **Docs :** le site Sphinx unique est dans ozSolver (`docs/`) ; il lit `python/oz_maya` de ce package pour l'autodoc.
