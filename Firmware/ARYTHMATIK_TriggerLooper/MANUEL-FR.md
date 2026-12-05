# Trigger Looper — Manuel utilisateur

[English manual](MANUAL-EN.md) · [README du projet](README.md)

Le Trigger Looper transforme l’A‑RYTH‑MATIK en looper de triggers sur **six pistes**. Chaque pattern A ou B a sa propre longueur, de 1 à 32 pas. Les deux commencent à 16 pas, soit une mesure en 4/4 à quatre pas par temps.

## Premier patch

| Prise | Connexion |
|---|---|
| `OUT 1` à `OUT 6` | Entrées trigger de six voix, enveloppes ou autres destinations. Une sortie par piste. |
| `CLK` | Horloge externe en mode `EXT`. Chaque front montant avance d’un pas. |
| `RST` | Triggers 0–5 V pour enregistrer en prise ou demander un fill en lecture. |

1. Branche `OUT 1` sur l’entrée trigger d’un kick. À l’allumage, le module attend une horloge externe sur le pattern A.
2. Pour jouer sans horloge externe, maintiens l’encodeur enfoncé, tourne d’un cran à droite et relâche. Clique sur **Source** pour passer à `INT`, puis sélectionne **Back**. Le tempo interne démarre à 120 BPM.
3. Sélectionne la piste 1, clique pour l’armer et attends `REC`. Tape quatre coups espacés d’un temps. La boucle les rejoue à partir du prochain pas 1.

Le menu propose aussi **Tempo** (40 à 240 BPM), **Stop** et **Start**. Stop coupe les sorties et ramène la tête de lecture au début. Start joue le pas 1 immédiatement en `INT` ou au prochain front de `CLK` en `EXT`. La LED suit l’horloge active. En `INT`, les signaux sur `CLK` sont ignorés.

## Commandes de l’encodeur

| Geste depuis l’écran principal | Action |
|---|---|
| Tourner | Choisir une piste. La flèche `>` indique la sélection. |
| Clic court | Armer une prise d’un tour. |
| Maintenir environ une seconde, puis relâcher | Armer un overdub continu. Pendant l’overdub, le même geste termine la prise. |
| Maintenir au moins deux secondes en lecture, puis relâcher | Vider la piste sélectionnée. |
| Maintenir et tourner à gauche, puis relâcher | Ouvrir `MUTE`. |
| Maintenir et tourner à droite, puis relâcher | Ouvrir le menu caché. |

Si l’encodeur tourne à l’envers, maintiens-le enfoncé et tourne d’un cran à gauche pour atteindre le menu. Clique sur **Encoder Normal** ou **Encoder Reverse** pour basculer le sens. Le réglage prend effet immédiatement et est conservé en EEPROM au rallumage.

## Enregistrer et annuler une prise

- **Un tour.** Clique pour afficher `ARM`. Une nouvelle pression relâchée avant le pas 1 annule l’armement. Au pas 1, `REC` s’affiche. Tape sur l’encodeur ou envoie des triggers dans `RST`. Les frappes apparaissent avec des cases évidées, puis rejoignent le pattern à la fin du tour.
- **Overdub continu.** Maintiens environ une seconde et relâche pour afficher `ARM+`. Au pas 1, `DUB` s’affiche. Tu peux ajouter des frappes pendant autant de tours que tu veux. Chaque nouveau pas joue au prochain passage. Maintiens à nouveau environ une seconde et relâche pour terminer et sauvegarder. La lecture continue à la même position.
- **Annuler un overdub.** Dans le menu, **Undo overdub** indique le pattern et la piste concernés. La commande retire les pas ajoutés par le dernier overdub qui a changé le pattern. Le motif de départ et les pas retravaillés par la suite sont conservés. Une seule prise peut être annulée, et l’historique repart à vide à l’allumage.

Le looper quantifie une frappe vers le pas courant ou le suivant, selon la moitié de l’intervalle d’horloge où elle arrive. Avec un seul front reçu, il utilise le pas courant. Plusieurs frappes au même pas activent la même case. Les sorties ordinaires produisent des impulsions d’environ 10 ms. En `EXT`, espace les fronts d’au moins 12 ms pour laisser le temps aux sorties de redescendre.

## Placer des pas et des ratchets

1. Sélectionne une piste, ouvre le menu caché et clique sur **Edit track N**.
2. Tourne pour déplacer le cadre sur les pas du pattern. L’écran affiche les pas 1 à 16 et 17 à 32 sur deux pages. Il suit le curseur en édition et la tête de lecture en jeu. Clique pour activer ou désactiver la case sélectionnée. Une case pleine est active.
3. Sur un pas, maintiens l’encodeur enfoncé et tourne pour ouvrir ses réglages de ratchet. Tourne pour choisir **Hits** (1 à 16 coups). Clique pour passer à l’**Spread** (25, 50, 75 ou 100 % du pas), puis à la **courbe** (**Even** pour une courbe régulière, **Accelerating** pour une courbe accélérée). Clique encore pour revenir à la grille.
4. Maintiens environ une seconde, puis relâche pour quitter et sauvegarder. Tu peux éditer avec l’horloge arrêtée ou sans câble sur `CLK` et `RST`.

Un étalement plus court rapproche les coups. En courbe accélérée, les intervalles raccourcissent pendant le roulement. Avec deux coups, il n’y a qu’un intervalle et les deux courbes donnent le même résultat. En `EXT`, un ratchet utilise la dernière durée de pas mesurée. Après le premier front, le pas joue un seul coup. Un front anticipé coupe le roulement en cours. Si l’étalement ne laisse pas au moins 0,75 ms entre tous les coups, le looper réduit le nombre joué.

## Jouer en live

### Mutes directs

Maintiens l’encodeur et tourne à gauche pour ouvrir `MUTE`. Tourne pour sélectionner une piste et clique pour couper ou rétablir sa sortie. Un numéro en vidéo inverse indique une piste muette. La coupure interrompt aussi un ratchet en cours. La piste rétablie rejoue dès son prochain pas actif.

Maintiens environ une seconde et relâche pour revenir à la grille principale. Les mutes suivent les sorties dans A, B et les fills. Ils restent actifs en quittant l’écran et repartent à zéro à l’allumage.

### Patterns A/B et fills

- **Régler la longueur.** Dans **Patterns A/B**, clique sur **Length A** ou **Length B** pour choisir le pattern à modifier pendant que la lecture continue. Tourne pour choisir 1 à 32 pas, puis clique pour sauvegarder. La nouvelle longueur prend effet au prochain pas 1 de ce pattern. Raccourcir la boucle masque les pas suivants. Ils redeviennent accessibles si tu rallonges la boucle.
- **Changer de pattern.** Dans **Patterns A/B**, clique sur **Play A** ou **Play B**. Le changement se fait au prochain pas 1 de la boucle entière. Avec le transport arrêté ou avant le premier front, il prend effet tout de suite.
- **Créer une variation.** Sélectionne **Copy A>B** ou **Copy B>A**, maintiens environ une seconde, puis relâche. La copie remplace la longueur, les six pistes et les ratchets du pattern de destination.
- **Jouer un fill.** En `PLAY`, un trigger sur `RST` prépare un fill pour le prochain pas 1. Si les six pistes sont sélectionnées, le pattern de variation joue sur toute sa longueur. Le pattern principal reprend ensuite au pas 1. L’écran affiche `FILL+` en attente et `FILL` pendant la lecture. Il faut au moins un pas actif sur une piste sélectionnée dans la longueur du pattern de variation. Les triggers reçus pendant le fill sont ignorés jusqu’au retour du pattern principal.
- **Choisir les pistes du fill.** Dans **Patterns A/B → Fill tracks**, tourne pour choisir une piste et clique pour changer son état. Les pistes soulignées empruntent les pas et les ratchets de l’autre pattern pendant un tour. Les autres continuent de jouer le pattern principal. Maintiens l’encodeur, puis relâche pour revenir au menu. Les fills partiels demandent la même longueur pour A et B. Sélectionne les six pistes pour un fill complet avec des longueurs indépendantes, ou décoche-les toutes pour désactiver le fill. Les six pistes sont sélectionnées à l’allumage. Un fill en cours garde sa sélection jusqu’à la fin du tour.

En prise, `RST` enregistre les frappes. Armer une prise annule les demandes de fill et de changement de pattern en attente.

### Patch de test A/B

Règle l’horloge sur `INT` à 120 BPM avec 16 pas par pattern. Branche `OUT 1` sur un kick, `OUT 2` sur une caisse claire ou un clap, `OUT 3` sur un charley fermé et une source de triggers manuels sur `RST`. Programme A, copie A vers B et modifie B comme suit.

| Voix | Pattern A | Variation B |
|---|---|---|
| Kick | 1, 5, 9, 13 | Mêmes pas |
| Caisse claire | 5, 13 | Ajoute 14 et 16 |
| Charley | 3, 7, 11, 15 | Pas 15 sur **4 coups, 50 %, Accelerating** |

1. Reviens sur A. Envoie un trigger sur `RST` vers le pas 8. B joue au prochain pas 1 pendant un tour, puis A reprend.
2. Toujours sur A, sélectionne **Play B** au milieu d’un tour. B démarre au pas 1 et reste actif. Le roulement revient à chaque mesure.
3. Ouvre `MUTE` et coupe le kick. Change de pattern ou lance un fill. Le kick reste muet jusqu’à ce que tu réactives sa piste.
4. Reviens sur A et ajoute un kick au pas 3 dans B seulement. Sélectionne les pistes 2 et 3 dans **Fill tracks**, puis lance un fill. La caisse claire et le charley jouent leur variation. Le kick reste sur A, sans frappe au pas 3.

## Sauvegarder et effacer

A et B sont enregistrés séparément en EEPROM avec leur longueur, leurs pistes et leurs ratchets. Un changement de longueur, une prise terminée, la sortie de l’éditeur, une copie, un effacement ou une annulation de prise sauvegardent le pattern concerné. Au démarrage, le looper recharge A et B et revient sur A en `EXT`. Les anciennes sauvegardes sont reprises à 16 pas dans leurs patterns respectifs. Les versions à un seul pattern sont reprises dans A. En cas de coupure pendant l’écriture, le module peut reprendre la sauvegarde précédente.

- **Vider une piste.** Sélectionne-la sur l’écran principal, maintiens l’encodeur au moins deux secondes, puis relâche.
- **Vider le pattern actif.** Dans le menu, sélectionne **Clear A (2 s)** ou **Clear B (2 s)**. Maintiens au moins deux secondes, puis relâche. L’effacement se sauvegarde automatiquement.

## Installer le firmware

Débranche l’alimentation Eurorack avant de connecter le Nano en USB. Ouvre [ARYTHMATIK_TriggerLooper.ino](ARYTHMATIK_TriggerLooper.ino) dans l’IDE Arduino et installe **Adafruit GFX Library** et **Encoder** (Paul Stoffregen). Sélectionne **Arduino Nano**, avec **ATmega328P** ou **ATmega328P (Old Bootloader)** selon la carte, puis téléverse. La variante LGT8F328P reste à valider. [Guide Modulove](https://dl.modulove.de/module/arythmatik/)

Depuis la racine du dépôt, tu peux aussi compiler avec Arduino CLI.

```sh
arduino-cli compile --fqbn arduino:avr:nano:cpu=atmega328 ARYTHMATIK_TriggerLooper
```
