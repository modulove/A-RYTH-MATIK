# Patch Responder — Manuel V1

[English manual](MANUAL-EN.md) · [Accueil](README.md)

Un front montant sur `CLK` lance une phrase de quatre pas. À chaque pas, le firmware déclenche un module externe et attend un front montant sur `RST` avant de poursuivre. Le quatrième retour déclenche la sortie de fin.

| Prise | Fonction |
|---|---|
| `CLK` | Départ de phrase. Les fronts reçus pendant la phrase ou pendant un défaut sont ignorés. |
| `RST` | Retour du module externe, par exemple la fin de cycle (`EOC`) d’une enveloppe AD ou d’un burst. |
| `OUT 1` | Trigger de demande à chaque pas. |
| `OUT 2` à `OUT 5` | Départ des pas 1 à 4 respectivement, en même temps que `OUT 1`. |
| `OUT 6` | Trigger au quatrième retour accepté. |

Les triggers durent environ 5 ms. Pendant la phrase, l’OLED affiche le pas en grand au-dessus de quatre repères. Le contour épais signale le pas en cours et les repères pleins indiquent les retours validés. Le clic de l’encodeur acquitte les défauts.

## Premier essai

1. Branche `OUT 1` sur l’entrée trigger d’une enveloppe AD, puis sa sortie `EOC` sur `RST`. L’enveloppe ouvre un VCA traversé par un oscillateur.
2. Envoie une impulsion sur `CLK`. Vérifie que tu entends quatre frappes et que les LED des sorties 2 à 5 s’allument dans l’ordre. La LED de la sortie 6 s’allume au dernier retour. Change le decay pour vérifier que l’espacement suit le cycle de l’enveloppe.
3. Retire le câble de retour et relance. Après 2 s, l’écran affiche `NO RETURN` et la sortie 6 ne déclenche pas. Rebranche le retour, clique sur l’encodeur, puis renvoie un front sur `CLK` pour repartir du pas 1.
4. Avec une source de test, envoie deux fronts de retour espacés de 5 ms à la place de l’EOC. Vérifie que la paire ne valide qu’un pas.

Après chaque retour accepté, le firmware ignore les fronts sur `RST` pendant 10 ms et attend que l’entrée redevienne basse avant d’émettre la demande suivante. Après le quatrième retour, la même garde précède le réarmement de `CLK`. Un doublon reçu après l’émission de la demande suivante peut être pris pour son retour.

Si `RST` est déjà haut au départ, le premier trigger attend que l’entrée retombe. Si elle reste haute 2 s au départ ou après un retour accepté, l’écran affiche `RST HIGH`. Pour réarmer après un défaut, clique sur l’encodeur (`Press to rearm`). Si l’entrée est encore haute, l’écran affiche `Waiting for RST low` jusqu’à ce qu’elle retombe. Le prochain front sur `CLK` lance le pas 1.

## Compiler et téléverser

Dans l’IDE Arduino, ouvre `ARYTHMATIK_PatchResponder.ino` et sélectionne **Arduino Nano**, processeur **ATmega328P**. Installe **Adafruit SSD1306** avec ses dépendances et sélectionne le port du module. Pour un Nano à ancien bootloader, choisis **ATmega328P (Old Bootloader)**.

~~~sh
arduino-cli compile --fqbn arduino:avr:nano:cpu=atmega328 ARYTHMATIK_PatchResponder
arduino-cli upload --fqbn arduino:avr:nano:cpu=atmega328 --port PORT_DU_NANO ARYTHMATIK_PatchResponder
~~~

En ligne de commande, remplace `atmega328` par `atmega328old` dans les deux commandes si nécessaire.
