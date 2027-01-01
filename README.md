# HD2 Gore Enhanced

Simulation du sang pour **Hidden & Dangerous 2: Sabre Squadron** : un plugin
ASI qui remplace les effets de sang d'origine par un fluide calculé en temps
réel, sur les corps comme sur le décor.

## Ce que fait le mod

- **Circulation** : chaque homme touché a 4,7 à 5,6 L de sang, un pouls et une
  pression qui réagissent à la perte. Les plaies sont artérielles, veineuses ou
  capillaires selon la zone touchée ; elles coagulent, et le cœur s'arrête
  quelques secondes après la mort.
- **Jets et projections** : seules les plaies artérielles (zones artérielles
  comme le cou, le haut des bras ou les cuisses) giclent au rythme du pouls et
  projettent un jet à l'impact ; les autres blessures projettent beaucoup moins
  de gouttelettes et moins loin. Les balles dégagent aussi une brume de sang
  discrète à l'impact, sur les ennemis comme sur les cadavres. Le personnage
  contrôlé par le joueur n'émet jamais de jet continu (seulement des
  gouttelettes et de la brume à chaque impact de balle), mais ses taches
  évoluent normalement.
- **Trousse de soin** : utiliser une trousse de soin efface complètement toutes
  les traces de sang sur le personnage contrôlé par le joueur.
- **Écoulement** : sur le décor, un film liquide par cellules de 4 mm suit la
  pente et le relief réels du terrain, coule le long des murs, goutte, forme
  des flaques et est absorbé selon le matériau. Sur une paroi il se divise en
  filets : droits et longs sur le verre ou le métal, sinueux sur la pierre,
  vite absorbés par la terre ou la toile.
- **Uniformes et peau** : le sang part de la plaie, imbibe le tissu de proche
  en proche, coule selon la posture et goutte des ourlets. Tissu, cuir, métal
  et peau se comportent différemment.
- **Rendu** : le sang filtre la lumière déjà calculée par le jeu, donc il suit
  l'éclairage ambiant, de jour comme de nuit. Il brunit et mate en séchant.

## Installation

Il faut :

- l'édition GOG, `HD2_SabreSquadron.exe` (SHA-256 `1eebde47…e78c`) et
  `LS3DF.dll` (`12c61eed…56ee`). Le plugin vérifie ces empreintes et reste
  inactif sur toute autre version ;
- un chargeur ASI, soit `d3d8.dll` de l'Ultimate ASI Loader de ThirteenAG ;
- DXVK avec prise en charge de D3D8 (fourni par Proton et Wine-GE récents). Le
  mod ne dessine rien avec le Direct3D 8 de Windows ;
- [zig](https://ziglang.org) pour compiler.

```sh
./build.sh                                # tests hors jeu, puis build/HD2.GoreEnhanced.asi
./install.sh "/chemin/Hidden and Dangerous 2"
./install.sh --remove "/chemin/Hidden and Dangerous 2"
```

Sans chemin, `install.sh` cherche le jeu dans `~/Games` et `~/.wine`.
L'installation ajoute deux fichiers dans `scripts/` et n'en modifie aucun autre :
il n'y a rien à restaurer après le retrait.

Les réglages (quantité, jets, coagulation, viscosité, accroche, opacité, limites) sont décrits dans
[config/HD2.GoreEnhanced.ini](config/HD2.GoreEnhanced.ini). Une mise à jour
conserve ceux déjà installés et ajoute les nouveaux.

## Vérifié

Essais du 29 décembre 2026 : édition GOG, GE-Proton11-20 (DXVK 3.2.1), RTX 5090,
1280×720, avec RagdollOverhaul 4.4 (4.5.1 pour les rechargements), CharacterLOD 2.0, ModIntegration, CutsceneFix
et WidescreenFix chargés. Les coups étaient déclenchés par un outil de test qui
appelle la fonction de dégâts du jeu.

- Blessures par balle, explosion et lame ; jets, projections au sol et sur un
  mur, coulures, filets dans le sens de la pente, imbibition des uniformes.
- Mission de jour dans le désert, de nuit dans la neige, et en sous-bois.
- 15 minutes de tirs sur 11 hommes avec un changement de mission : aucun
  plantage, mémoire stable (environ 775 Mo pour tout le jeu), 76 à 95 images/s,
  0,5 à 2,6 ms par image dans le thread du jeu.
- Chargement d'une sauvegarde et redémarrage de mission répétés : décor et
  corps redeviennent propres, et le sang fonctionne ensuite normalement.
- Avec 11 blessés et plus de 400 carrés de décor tachés, un pas de calcul
  dépasse parfois 16 ms : l'écoulement ralentit alors un peu, pas l'affichage.

## Limites

- Seule la version indiquée ci-dessus est prise en charge.
- Le sang n'est pas enregistré dans les sauvegardes ni synchronisé en
  multijoueur ; il disparaît au changement ou au redémarrage de mission et à
  chaque chargement, y compris celui qui existait au moment de la sauvegarde.
- La carrosserie de certains véhicules n'est pas un objet mobile ordinaire
  pour le moteur. Le comportement des taches sur un véhicule qui roule n'a pas
  été vérifié en jeu.
- Les blessures n'ajoutent aucun dégât : la perte de sang est visuelle.
- Au-delà des limites de l'ini, les taches et les corps les plus anciens sont
  effacés en premier.
- L'alt-tab en plein écran exclusif n'a pas été testé.

## Organisation du code

| Fichier | Rôle |
|---|---|
| `src/plugin.cpp` | accroches dans le jeu, thread de calcul, échanges |
| `src/engine.h` | adresses et structures du moteur LS3DF |
| `src/scenery.h`, `src/surfaces.h` | import de la géométrie du décor |
| `src/sim.h` | circulation, plaies, jets, gouttes |
| `src/tile.h` | film liquide sur le décor |
| `src/atlas.h`, `src/body.h` | dépliage des corps, écoulement et imbibition |
| `src/material.h` | propriétés des surfaces |
| `src/render.cpp`, `shaders/blood.hlsl` | rendu Direct3D 9, shaders SM3 |
| `tests/` | tests, banc de mesure et comparaison des coulures par matériau (`flow.cpp`), hors jeu |

`./build.sh shaders` recompile aussi le HLSL (demande wine et
`d3dcompiler_47.dll`) ; le résultat est déjà fourni dans `src/shaders.inc`.

## Principes de distribution

- Ne pas ajouter au dépôt d'exécutable, d'archive, de texture, de son ou de
  donnée extraite du jeu.
- Distribuer uniquement les créations originales et les instructions
  nécessaires, dans la mesure permise par leurs licences.
- Indiquer les versions testées et ne pas présenter une hypothèse comme un
  résultat vérifié.
- Respecter les règles de la plateforme d'hébergement et les droits des
  titulaires concernés.

## Contribuer

Les contributions sont les bienvenues, en particulier les notes de
compatibilité reproductibles, les propositions de conception et les tests.
Consultez [CONTRIBUTING.md](CONTRIBUTING.md) avant d'ouvrir une issue ou une
pull request.

## Licence

Le code original ajouté à ce projet est publié sous licence MIT ; voir
[LICENSE](LICENSE). Cette licence ne s'applique pas à Hidden & Dangerous 2,
à ses marques, ni à ses fichiers ou contenus. Aucun contenu du jeu n'est
fourni par ce dépôt.

Ce projet est indépendant et n'est ni affilié à ni approuvé par les
titulaires des droits de Hidden & Dangerous 2.
