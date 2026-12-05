# Collision · Manuel

[English](MANUAL-EN.md)

Collision transforme deux horloges ou séquences de triggers en événements rythmiques. Branche une source sur `CLK` et l’autre sur `RST`. Chaque front montant compte comme une frappe. Sur Collision, `RST` est la seconde entrée rythmique.

## Premier patch

1. Branche deux horloges indépendantes, à **120 BPM sur `CLK`** et **121 BPM sur `RST`**, avec un trigger par noire. Lance-les ensemble.
2. Laisse la fenêtre de rencontre à **20 ms**.
3. Relie les six sorties à des entrées trigger, par exemple selon le tableau.

| Sortie | Déclenchement | Voix suggérée |
|---|---|---|
| 1 · Rencontre | Deux frappes dans la fenêtre | Cymbale courte |
| 2 · CLK seul | Frappe isolée sur `CLK` | Kick |
| 3 · RST seul | Frappe isolée sur `RST` | Rimshot |
| 4 · CLK d’abord | Rencontre où `CLK` arrive en premier | Tom aigu à gauche |
| 5 · RST d’abord | Rencontre où `RST` arrive en premier | Tom grave à droite |
| 6 · Événement | Un trigger par rencontre ou frappe isolée | Charley fermé |

Quand les deux horloges se rapprochent, le kick et le rimshot cèdent la place à la cymbale. Les toms font entendre laquelle des deux horloges passe devant. À ces tempos, les deux trains se recroisent environ une fois par minute.

## Encodeur et écran

- **Tourne** pour régler la fenêtre de **2 à 50 ms** par pas de **1 ms**. Elle revient à **20 ms** à l’allumage. Une fenêtre déjà ouverte garde la durée en vigueur à l’arrivée de son premier front.
- **Clique** pour ouvrir les diagnostics, puis clique de nouveau pour revenir à l’accueil. Les six cases de l’accueil s’inversent brièvement quand leurs sorties déclenchent.
- Le logo signé `s0ca` s’affiche environ **1,4 s** au démarrage. Les entrées restent actives pendant cet écran.

## Quand les sorties partent

Le premier front ouvre la fenêtre. Un front de l’autre entrée peut le rejoindre jusqu’à la borne incluse. Si plusieurs fronts sont admissibles, le plus ancien est choisi. Chaque front sert une seule fois.

Les sorties sont déclenchées à la fin de la fenêtre. Avec **20 ms**, un `CLK` à 0 ms suivi d’un `RST` à 7 ms déclenche **1, 4 et 6 à 20 ms**. Deux fronts de même horodatage déclenchent uniquement **1 et 6**.

## Diagnostics

- **6 SKIP** et **1-5 SKIP** comptent les impulsions sautées. Chaque jack émet une impulsion de **2 ms** suivie d’au moins **1 ms** à l’état bas. Si deux événements sont dus à moins de **3 ms** d’intervalle sur le même jack, le second pulse est sauté. Les autres jacks restent indépendants.
- **OVF** compte les débordements. Collision annule les événements en attente, laisse se terminer les impulsions déjà parties et affiche **WAIT**. Le traitement reprend au premier front après une fenêtre complète sans frappe sur les deux entrées. Chaque nouveau front pendant l’attente relance ce délai.
- **FILE MAX** indique le pic d’occupation de la file de capture depuis l’allumage, sur **32 places**.

## Installation

1. Débranche l’alimentation Eurorack avant de connecter le Nano en USB.
2. Dans l’IDE Arduino, installe **Adafruit GFX Library** avec ses dépendances et **Encoder** de Paul Stoffregen.
3. Ouvre [ARYTHMATIK_Collision.ino](ARYTHMATIK_Collision.ino) depuis le dossier complet du sketch. Sélectionne **Arduino Nano**, le port USB et **ATmega328P** ou **ATmega328P (Old Bootloader)** selon ta carte, puis téléverse.

Pour la compilation en ligne de commande et les essais à l’analyseur logique, voir le [README technique](README.md).
