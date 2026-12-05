# A‑RYTH‑MATIK Trigger Looper

[English](#english) · [Français](#français)

[English manual](MANUAL-EN.md) · [Manuel français](MANUEL-FR.md)

[Releases and HEX downloads](https://github.com/s0ca/A-RYTH-MATIK_CFW/releases) · [Changelog EN/FR](CHANGELOG.md)

## English

Six trigger tracks, one per output. Each pattern has 1–32 steps and defaults to 16. At four steps per beat, 16 steps give one bar in 4/4 and 32 give two bars.

### Quick start

- **Clock and transport.** The module boots into pattern A with external clock selected. Patch an external clock to `CLK`, or hold the encoder and turn it one detent clockwise to open the menu. Select **Source** to switch to `INT` at 120 BPM. Use **Tempo** to set 40–240 BPM and **Start** to restart from step 1.
- **Record.** Select a track and click to arm a one-loop take. Hold for about one second and release to arm continuous overdub. Recording begins at the next step 1. Tap the encoder or send triggers to `RST`. Hold for another second and release to end and save an overdub. **Undo overdub** removes the steps added in the last overdub.
- **Edit steps and ratchets.** Choose **Edit track N** in the menu. Turn to select a step and click to toggle it. Hold and turn on a step to edit **Hits** (1–16), **Spread** (25–100%), and the curve (**Even** or **Accelerating**). Hold for about one second and release to leave the editor and save.
- **Live mutes.** From playback, hold the encoder and turn it one detent counterclockwise. Turn to choose a track and click to mute or unmute it. Hold for about one second and release to return to the main screen. Mutes follow the outputs across patterns and fills.
- **Patterns and fills.** In **Patterns A/B**, select **Length A** or **Length B** to set that pattern's length without switching playback. The grid shows up to 16 steps per page. A pattern switch or an `RST` fill starts at the next step 1 of the full loop. A fill plays the alternate pattern for its full length, then returns to step 1 of the main pattern. Both patterns and their lengths are saved separately to EEPROM. Earlier saves are imported at 16 steps. Use **Encoder Normal** / **Encoder Reverse** to save the encoder direction.

### A/B and RST fill test patch

Set `INT` to 120 BPM and use 16 steps for both patterns. Patch `OUT 1` to a kick, `OUT 2` to a snare or clap, `OUT 3` to a closed hi-hat, and a manual trigger source to `RST`. Program A, select **Patterns A/B → Copy A>B**, then edit B.

| Voice | Pattern A | Variation B |
|---|---|---|
| Kick | 1, 5, 9, 13 | Same steps |
| Snare or clap | 5, 13 | Add steps 14 and 16 |
| Hi-hat | 3, 7, 11, 15 | Set step 15 to **4 hits, 50%, Accelerating** |

1. Return to A. Send a trigger to `RST` around step 8. The screen shows `FILL+`, then `B FILL` from the next step 1. B plays once and A resumes.
2. Select **Play B** partway through A. B starts at the next step 1 and stays active. The roll repeats every bar.

### Install

Disconnect Eurorack power before connecting the Nano over USB. Open [ARYTHMATIK_TriggerLooper.ino](ARYTHMATIK_TriggerLooper.ino) in Arduino IDE, install **Adafruit GFX Library** and **Encoder** (Paul Stoffregen), and upload to **Arduino Nano** using the bootloader setting for your board. See the [English manual](MANUAL-EN.md) for the full control reference and Arduino CLI command.

## Français

Six pistes, une par sortie. Chaque pattern a une longueur de 1 à 32 pas, avec 16 pas par défaut. À quatre pas par temps, 16 pas donnent une mesure en 4/4, et 32 en donnent deux.

### Choisir l’horloge

- **EXT** est le mode au démarrage. Branche l’horloge sur `CLK`. Le premier front montant joue le pas 1, puis chaque front avance d’un pas.
- En mode `PLAY`, maintiens l’encodeur enfoncé et tourne-le vers la droite pour ouvrir le menu caché. Relâche, puis clique sur **Source** pour basculer entre **EXT** et **INT**. L’horloge interne démarre à **120 BPM**, avec quatre pas par temps. Les signaux reçus sur `CLK` sont ignorés en mode **INT**. Si la boucle tournait déjà, le changement de source conserve la position et la lecture reprend au pas suivant. La LED d’horloge suit la source choisie.
- Dans le menu, clique sur **Tempo**, tourne pour régler de **40 à 240 BPM**, puis clique pour valider. Sélectionne **Back** pour retrouver les pistes. Le BPM est conservé jusqu’à l’extinction.
- **Stop** coupe les six sorties et remet la tête de lecture au début. **Start** rejoue le pas 1 immédiatement en **INT**, ou au prochain front montant sur `CLK` en **EXT**. Depuis l’écran `STOP`, le même geste permet de rouvrir le menu.

### Enregistrer

1. Tourne l’encodeur pour choisir la piste. L’OLED indique la piste avec `>`.
2. Clique sur l’encodeur pour armer la piste. L’écran affiche `ARM`. Une nouvelle pression avant le début de la prise annule l’armement si tu la relâches avant le pas 1.
3. Au prochain pas 1, l’écran affiche `REC`. Tape sur l’encodeur, envoie des triggers 0–5 V dans `RST`, ou combine les deux. Tu peux aussi armer avant de démarrer l’horloge.
4. Au pas 1 suivant, les nouvelles frappes rejoignent le motif et deviennent audibles. Les six pistes continuent de jouer leurs motifs existants pendant la prise. Tu peux réarmer une piste pour lui ajouter des frappes.

L’écran montre les frappes de la prise avec des cases évidées et les pas enregistrés avec des cases pleines.

La quantification estime le pas le plus proche à partir du dernier intervalle de l’horloge active. Une frappe dans la première moitié rejoint le pas courant, et une frappe dans la seconde moitié rejoint le suivant. Sans intervalle mesuré, elle rejoint le pas courant. Plusieurs frappes sur le même pas donnent un seul trigger. En mode externe, utilise des fronts espacés d’au moins 12 ms pour laisser les sorties redescendre entre deux impulsions d’environ 10 ms.

#### Overdub continu

1. Sur la piste choisie, maintiens l’encodeur environ une seconde puis relâche. L’écran affiche `ARM+`. La prise commence au prochain pas 1, avec l’indication `DUB`.
2. Tape sur l’encodeur ou envoie des triggers dans `RST` sur autant de tours que tu veux. Les nouveaux pas s’ajoutent au motif et deviennent audibles quand la tête de lecture les atteint.
3. Maintiens à nouveau l’encodeur environ une seconde puis relâche pour terminer la prise et la sauvegarder. La lecture continue à la même position.

Pour revenir sur le dernier overdub qui a ajouté des frappes, ouvre le menu caché et clique sur **Undo overdub**. L’écran indique le pattern et la piste concernés. La commande retire les pas ajoutés lors de cette prise et laisse en place le motif de départ ainsi que les pas retravaillés depuis. La boucle résultante est sauvegardée en EEPROM. L’historique d’annulation contient une seule prise et repart à vide au rallumage.

### Patterns A/B et fills

- Dans le menu caché **Patterns A/B**, ouvre **Length A** ou **Length B** pour régler le pattern voulu sans changer celui en lecture. Tourne pour choisir 1 à 32 pas, puis clique pour valider. La nouvelle longueur prend effet au prochain pas 1 de ce pattern. Les pas masqués par un raccourcissement reviennent si tu rallonges le pattern.
- Clique sur **Play A** ou **Play B**. Le changement se fait au prochain pas 1 de la boucle entière, même si les patterns ont des longueurs différentes. Si l’horloge attend son premier front ou si le transport est arrêté, le choix prend effet immédiatement.
- Pour créer une variation, sélectionne **Copy A>B** ou **Copy B>A**, puis maintiens l’encodeur environ une seconde et relâche. La copie remplace la longueur, les six pistes et les ratchets du pattern de destination.
- En lecture, envoie un trigger sur `RST` pour lancer l’autre pattern au prochain pas 1. Il joue sur toute sa longueur, puis le pattern principal reprend au pas 1. L’écran affiche `FILL+` en attente puis `FILL` pendant la variation. Un pattern de variation vide ne déclenche pas de fill. Les triggers reçus pendant le fill sont ignorés.
- En prise, `RST` enregistre les frappes. Armer une prise annule le fill en attente et tout changement A/B en attente. Entrer dans l’éditeur conserve également le pattern que tu as sélectionné pour le modifier.

#### Patch de test A/B et fill via RST

Règle l’horloge sur **INT à 120 BPM** avec 16 pas par pattern. Patche `OUT 1` vers un kick, `OUT 2` vers une caisse claire ou un clap, et `OUT 3` vers un charley fermé. Branche une source de triggers manuels sur `RST`.

Programme le pattern A, puis utilise **Patterns A/B → Copy A>B**. Passe sur B pour ajouter la variation. Les numéros du tableau correspondent aux pas 1 à 16 de l’éditeur.

| Voix | Pattern A | Variation B |
|---|---|---|
| Kick | 1, 5, 9, 13 | Garde les mêmes pas |
| Caisse claire | 5, 13 | Ajoute les pas 14 et 16 |
| Charley | 3, 7, 11, 15 | Règle le pas 15 sur **4 coups, 50 %, Accelerating** |

1. **Fill d’un tour.** Reviens sur A. En `PLAY`, envoie un trigger sur `RST` vers le pas 8. L’écran affiche `FILL+`, puis `B FILL` au pas 1 suivant. La caisse claire et le roulement jouent la variation pendant un seul tour, puis A reprend.
2. **Passage permanent.** Toujours sur A, sélectionne **Play B** au milieu d’un tour. Le module finit le tour de A, passe à B au pas 1 et y reste. Le roulement revient à chaque mesure.

### Mutes en live

1. Depuis l’écran principal en `PLAY`, maintiens l’encodeur enfoncé et tourne d’un cran vers la gauche. Relâche pour utiliser l’écran `MUTE`.
2. Tourne pour choisir une piste et clique pour la couper ou la rétablir. Un numéro en vidéo inverse indique une piste muette. La coupure est immédiate, même pendant un ratchet. La piste rétablie rejoue dès son prochain pas actif.
3. Maintiens l’encodeur environ une seconde puis relâche pour revenir à l’écran principal.

Un mute agit sur la sortie correspondante dans les deux patterns, y compris pendant un fill. Les mutes restent actifs en quittant l’écran `MUTE` et repartent à zéro à l’allumage. Les pas et leurs ratchets restent enregistrés dans les patterns.

### Placer des pas à la main

1. Sélectionne une piste sur l’écran principal. Ouvre le menu caché en maintenant l’encodeur enfoncé et en le tournant vers la droite, puis choisis **Edit track N**.
2. Tourne l’encodeur pour déplacer le cadre sur les pas du pattern. La grille montre les pas 1 à 16, puis les pas 17 à 32. Elle suit le curseur en édition et la tête de lecture en jeu. Clique pour activer ou désactiver le pas encadré.
3. Maintiens l’encodeur environ une seconde puis relâche pour quitter et sauvegarder tes modifications.

Tu peux éditer avec l’horloge arrêtée ou sans rien brancher sur `CLK` ni `RST`. Si la boucle tourne, chaque pas modifié est pris en compte au prochain passage. Pour modifier une autre piste, sélectionne-la sur l’écran principal avant de rouvrir l’éditeur.

### Programmer des ratchets

1. Dans l’éditeur, place le cadre sur le pas voulu. Maintiens l’encodeur enfoncé et tourne-le pour ouvrir les réglages du pas.
2. Relâche et tourne pour choisir **Hits** (1 à 16 coups). Clique pour passer à **Spread**, puis choisis **25, 50, 75 ou 100 %** de la durée du pas. Un pourcentage plus petit resserre le roulement.
3. Clique pour sélectionner la **courbe**. Tourne dans un sens pour **Even**, dans l’autre pour **Accelerating**. En accéléré, les intervalles raccourcissent au fil du roulement. Avec deux coups, il n’y a qu’un seul intervalle et les deux courbes sont identiques.
4. Clique pour revenir à la grille. Active le pas s’il est vide. Un appui d’environ une seconde, suivi du relâchement, quitte l’éditeur et sauvegarde les réglages avec les six pistes.

Le premier coup suit le début du pas. En **EXT**, le module se base sur le dernier intervalle mesuré et joue un seul coup tant qu’il n’a reçu qu’un front. Un front anticipé interrompt le roulement précédent. Lorsqu’une fenêtre est trop courte pour espacer tous les coups d’au moins 0,75 ms, le module réduit le nombre joué.

### Effacer les patterns

- **Une piste**. Sélectionne-la sur l’écran principal, maintiens l’encodeur au moins deux secondes, puis relâche.
- **Les six pistes du pattern actif**. Dans le menu caché, sélectionne **Clear A (2 s)** ou **Clear B (2 s)**, maintiens l’encodeur au moins deux secondes, puis relâche. Les effacements sont sauvegardés automatiquement en EEPROM.

### Sauvegarde automatique

Chaque pattern est sauvegardé séparément en EEPROM, avec sa longueur, ses six pistes et ses ratchets. Au démarrage, le module recharge A et B et attend le premier front `CLK` pour jouer le pas 1 de A. Les sauvegardes des versions précédentes sont reprises à 16 pas dans leurs patterns respectifs. Les versions à un seul pattern sont reprises dans A. Si l’alimentation est coupée pendant l’écriture, le module peut reprendre la sauvegarde précédente.

### Compiler et téléverser

Ouvre `ARYTHMATIK_TriggerLooper.ino` dans l’IDE Arduino et sélectionne **Arduino Nano**, processeur **ATmega328P** ou **ATmega328P (Old Bootloader)** selon ton Nano. Installe **Adafruit GFX Library** et **Encoder** (Paul Stoffregen) avec le gestionnaire de bibliothèques. Le pilote de l’OLED SSD1306 est inclus dans le sketch. Le brochage correspond à l’orientation standard de la façade. La variante LGT8F328P reste à valider.

```sh
arduino-cli compile --fqbn arduino:avr:nano:cpu=atmega328 ARYTHMATIK_TriggerLooper
```

Dans le menu caché, clique sur **Encoder Normal** ou **Encoder Reverse** pour basculer le sens. Le changement est immédiat et sauvegardé en EEPROM. Si le sens est inversé avant le réglage, ouvre le menu en maintenant l’encodeur enfoncé et en tournant d’un cran à gauche.

Débranche l’alimentation Eurorack avant de connecter le Nano en USB, comme indiqué par [Modulove](https://dl.modulove.de/module/arythmatik/). Le brochage est celui du [firmware de diagnostic Modulove](https://github.com/modulove/A-RYTH-MATIK/blob/main/Firmware/ARYTHMATIK_DEBUG/ARYTHMATIK_DEBUG.ino).

### Idée en réserve

Préécoute facultative des frappes, à reconsidérer si des utilisateurs la demandent.
