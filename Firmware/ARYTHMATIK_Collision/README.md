# Collision V1

[Manuel français](MANUEL-FR.md) · [English manual](MANUAL-EN.md)

Deux trains de triggers sur CLK et RST. L’encodeur règle la fenêtre de 2 à 50 ms, à 20 ms au démarrage. La durée est figée à la capture du premier front de chaque événement. La faceplate existante indique les six sorties.

Au démarrage, l’OLED affiche le motif de la façade et la signature `s0ca` pendant 1,4 s. Le traitement des triggers est déjà actif. L’accueil montre la fenêtre en millisecondes et les six sorties, qui s’inversent à l’écran quand elles déclenchent. Appuyer sur l’encodeur pour ouvrir les diagnostics, puis à nouveau pour revenir à l’accueil. L’indicateur `WAIT` signale l’attente du silence et `OVF` reste visible après un débordement.

| Sortie | Événement |
|---|---|
| 1 | Rencontre |
| 2 | CLK isolé |
| 3 | RST isolé |
| 4 | Rencontre, CLK en premier |
| 5 | Rencontre, RST en premier |
| 6 | Un trigger par rencontre ou coup isolé |

Un front rejoint le plus ancien candidat opposé dont la fenêtre inclut son horodatage. À horodatage égal, une rencontre active 1 et 6. Les événements arrivent à échéance à la fin de la fenêtre du premier front.

Chaque jack utilise 2 ms hauts et au moins 1 ms bas. Deux échéances espacées de moins de 3 ms sur le même jack font sauter le second pulse, compté dans `6 SKIP` ou `1-5 SKIP`. Les autres sorties restent indépendantes. La gigue de service peut décaler légèrement un pulse admis pour préserver ses durées haute et basse.

Il y a 32 places dans la file de capture et 32 événements en attente de traitement. La saturation de l’une des deux structures déclenche `OVF`, efface les fronts et événements en attente, et laisse se terminer les impulsions déjà hautes. Le silence requis avant la reprise utilise la fenêtre réglée au début du débordement. `FILE MAX` indique le pic de la file de capture depuis l’allumage.

## Compilation et essais hors carte

Arduino AVR Boards, Encoder et Adafruit GFX sont requis. Choisir `cpu=atmega328old` si le Nano utilise l’ancien bootloader.

```sh
arduino-cli compile --fqbn arduino:avr:nano:cpu=atmega328 --build-path build/Collision-Nano --output-dir build/Collision-Hex ARYTHMATIK_Collision
c++ -std=c++11 -Wall -Wextra -Werror ARYTHMATIK_Collision/tests/timing.cpp -o /tmp/collision-timing
/tmp/collision-timing
```

Le test hors carte vérifie les règles d’appariement, les files, le changement de fenêtre, les débordements de compteur et le seuil de retrigger logique. Il ne mesure pas les interruptions ni les sorties physiques.

## Release GitHub

Le workflow [Collision CI/CD](../.github/workflows/collision.yml) teste la logique, compile pour les deux bootloaders Nano et vérifie que les HEX sont identiques. Il prépare le HEX et le ZIP Arduino avec les manuels FR/EN. Pour reproduire ces artefacts localement, lance `bash scripts/build-collision.sh build/Collision-Release` depuis la racine du dépôt.

Une fois le workflow et les sources fusionnés sur `main`, crée le tag sur le commit à publier et pousse-le. Par exemple, après avoir synchronisé `origin/main`, lance `git tag collision-v0.1.0-beta.1 origin/main` puis `git push origin collision-v0.1.0-beta.1`. Les suffixes `-alpha.N`, `-beta.N` et `-rc.N` publient une préversion. Un tag sans suffixe publie une release stable. Collision ne change pas la release marquée **Latest** du dépôt.

## Essais au banc sur Nano

Brancher le générateur et l’analyseur avec une masse commune. Utiliser les jacks du module pour les signaux du rack. Si l’essai se fait directement sur le Nano, utiliser des signaux logiques 0–5 V. Capturer les deux entrées et les six sorties. Avec un module monté, sonder aussi D13 et D11 après le conditionnement d’entrée pour les essais de simultanéité. Identifier le port du Nano avant de téléverser.

| Stimulus | Attendu à 20 ms |
|---|---|
| CLK seul à 0, puis essai séparé avec RST seul | 2 + 6, puis 3 + 6, à échéance |
| Même pulse splitté sur les deux entrées | 1 + 6, aucune sortie d’ordre. Répéter en manipulant l’encodeur et pendant les rafraîchissements OLED. |
| Même pulse splitté pendant le démarrage, puis clic sur l’encodeur après l’accueil | 1 + 6 même pendant le logo. Vérifier la lisibilité de l’accueil, l’inversion des cases 1 et 6 et l’accès aux diagnostics sans sauter de pulse. |
| RST à 19,996 / 20,000 / 20,004 ms après CLK | Rencontre pour les deux premiers écarts horodatés. Deux isolés pour le dernier. Inverser les entrées et balayer la phase par rapport au timer pour relever l’incertitude physique autour de la borne. |
| CLK à 0, 4, 8 ms et RST à 9, 10 ms | 1 + 4 + 6 à 20 et 24 ms, 2 + 6 à 28 ms |
| CLK à 0, 2 et 3 ms, RST débranché | Sorties 2 et 6 aux échéances de 20 et 23 ms. Les deux compteurs SKIP montent de 1. Mesurer largeur, temps bas et gigue. |
| 20 vers 5 ms pendant une fenêtre ouverte, puis 5 vers 20 ms | L’ancienne échéance reste inchangée. Un nouveau premier front utilise le nouveau réglage. |
| Au moins 33 fronts CLK seuls dans une fenêtre de 50 ms, puis poursuite de la rafale | Provoque la saturation des événements en attente. `OVF` augmente, les événements en attente disparaissent et les impulsions déjà hautes se terminent. |
| Après OVF, injecter un front avant la fin du silence, puis attendre 50 ms depuis ce dernier front | Le front prématuré repousse la reprise. Le front suivant, après le silence requis, déclenche normalement. |

Noter le nombre de faux ordres, la gigue min/max, les durées mesurées et la cadence d’entrée maximale observée sans perte. Mesurer aussi la largeur minimale d’un trigger détectable. Deux transitions entre lectures du port peuvent échapper à la capture sans incrémenter `OVF`. Ces mesures conditionnent la validation pour fabrication.
