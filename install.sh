#!/bin/bash
# install.sh [DOSSIER_DU_JEU]            installe ou met à jour le mod
# install.sh --remove [DOSSIER_DU_JEU]   le retire
# Aucun fichier du jeu ou d'un autre mod n'est modifié.
set -e
cd "$(dirname "$0")"
remove=; [ "$1" = --remove ] && { remove=1; shift; }
game=${1:-$(find "$HOME/Games" "$HOME/.wine" -name HD2_SabreSquadron.exe -printf '%h\n' 2>/dev/null | head -1)}
[ -f "$game/HD2_SabreSquadron.exe" ] || { echo "Jeu introuvable. Usage : $0 [--remove] DOSSIER_DU_JEU" >&2; exit 1; }
echo "Jeu : $game"
if [ -n "$remove" ]; then
  rm -fv "$game/scripts/HD2.GoreEnhanced."{asi,ini,log}
  exit
fi
check() {
  [ "$(sha256sum "$game/$1" | cut -d' ' -f1)" = "$2" ] ||
    { echo "$1 : version non prise en charge, le mod refuserait de démarrer. Rien n'a été installé." >&2; exit 1; }
}
check HD2_SabreSquadron.exe 1eebde4710f800f712a05b1ecee2ba862c144f478df89b58e54c912e857ee78c
check LS3DF.dll 12c61eed2aec0c45700ad0a5ddfd7cbb3cbf0ea15ec67de155790bb24e7756ee
grep -qa InitializeASI "$game/d3d8.dll" 2>/dev/null ||
  { echo "Il manque un chargeur ASI (d3d8.dll de ThirteenAG, Ultimate ASI Loader)." >&2; exit 1; }
[ -f build/HD2.GoreEnhanced.asi ] || ./build.sh
mkdir -p "$game/scripts"
install -m 644 build/HD2.GoreEnhanced.asi "$game/scripts/"
if [ -f "$game/scripts/HD2.GoreEnhanced.ini" ]; then
  echo "Réglages existants conservés."
  # Ajoute à la fin les réglages apparus depuis, avec leur commentaire.
  awk -v RS='\r?\n' -v ORS='\r\n' '
    NR == FNR { if (match($0, /^[A-Za-z]+=/)) have[substr($0, 1, RLENGTH)] = 1; next }
    /^;/ { note = note $0 ORS; next }
    match($0, /^[A-Za-z]+=/) { if (!(substr($0, 1, RLENGTH) in have)) { printf "%s%s%s%s", ORS, note, $0, ORS } }
    { note = "" }' "$game/scripts/HD2.GoreEnhanced.ini" config/HD2.GoreEnhanced.ini > build/new.ini
  if [ -s build/new.ini ]; then
    grep -a '^[A-Z]' build/new.ini | sed 's/^/Nouveau réglage : /'
    cat build/new.ini >> "$game/scripts/HD2.GoreEnhanced.ini"
  fi
  rm -f build/new.ini
else
  install -m 644 config/HD2.GoreEnhanced.ini "$game/scripts/"
fi
echo "Installé dans $game/scripts"
