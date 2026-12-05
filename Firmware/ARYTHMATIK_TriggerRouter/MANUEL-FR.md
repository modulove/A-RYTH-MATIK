# Trigger Router · Manuel

[English](MANUAL-EN.md)

Le Trigger Router répartit une séquence de triggers entre les six sorties de l’A‑RYTH‑MATIK. Branche la séquence sur `CLK` et les sorties sur des voix, enveloppes ou autres entrées trigger. Chaque front montant sur `CLK` est traité comme une frappe.

| Mode | Répartition | Action de `RST` sur front montant |
|---|---|---|
| **Groups** | Chaque sortie reçoit de 0 à 16 coups consécutifs avant de passer à la suivante. Zéro saute la sortie. Les valeurs de départ jouent `1, 1, 2, 3, 3, 3` en boucle. | Repartir du premier groupe actif. |
| **Steps** | Boucle de 1 à 16 destinations, avancée d’un pas par frappe. Choisis `OUT 1–6` ou `-` pour un silence. La boucle initiale joue `1, 2, 3, 4, 5, 6`. | Repartir du pas 1. |
| **Interval** | La durée depuis la frappe précédente choisit la sortie. Avec les seuils initiaux, une durée < 35 ms joue `OUT 1`, puis < 70, 120, 200 et 350 ms jouent respectivement les sorties 2 à 5. À partir de 350 ms, c’est `OUT 6`. Les cinq seuils sont réglables par crans de 5 ms, de 5 à 1000 ms, dans l’ordre croissant. | Oublier la frappe précédente. Le premier coup après un reset, un changement de mode ou 10 s de silence joue `OUT 6`. |
| **Switch** | Toutes les frappes vont vers la sortie sélectionnée. Règle le nombre de sorties utilisées (1 à 6) et choisis la sortie de départ avec **Route**. | Passer à la sortie suivante et revenir à la première après la dernière. |
| **Random** | Tire une sortie à chaque frappe. Règle les poids de 0 à 16. Zéro coupe la sortie, et un poids plus élevé la rend plus fréquente. Par défaut, les six poids valent 1 et **No repeat** évite deux frappes successives sur la même sortie, dès que deux sorties ou plus sont actives. | Oublier la dernière sortie. Elle redevient éligible au prochain tirage. |

Quand `RST` et `CLK` sont détectés ensemble, `RST` s’applique avant la frappe.

Avec deux sorties actives et **No repeat** activé, **Random** alterne entre les deux après le premier tirage. Désactive **No repeat** si tu veux que les poids déterminent à eux seuls la fréquence des deux voix.

- **Accueil** · Tourne pour changer de mode et clique pour entrer dans ses réglages. **Last** montre la dernière destination, **Next** la suivante, et **Gap** le dernier intervalle mesuré.
- **Réglages** · Tourne pour choisir une ligne. Clique pour modifier sa valeur, puis clique à nouveau pour valider. Maintiens et relâche pour revenir à l’accueil. Les changements s’appliquent en direct. Modifier un groupe ramène la lecture au premier groupe actif.
- **Menu global** · Depuis l’accueil, maintiens l’encodeur environ 0,6 s, puis relâche. Clique sur **Encoder: Normal** ou **Encoder: Reverse** pour changer le sens. Maintiens et relâche à nouveau pour revenir à l’accueil. Le routage continue pendant la navigation.
- Les réglages, y compris le sens de l’encodeur, s’appliquent pendant la session. À l’allumage, le module revient aux valeurs de départ et au mode **Groups**.

## Premier patch

Branche un pattern de batterie sur `CLK` et trois percus sur les sorties 1 à 3. En **Groups**, tu obtiens deux coups sur la première, un sur la deuxième et trois sur la troisième. Branche un trigger de début de mesure sur `RST` pour retrouver ce départ à chaque mesure. Passe en **Switch** pour confier toute la mesure à une voix différente à chaque trigger de début de mesure.

## Installation

1. Récupère le ZIP Arduino sur la [release GitHub](https://github.com/s0ca/A-RYTH-MATIK_CFW/releases/tag/trigger-router-v0.1.2), puis décompresse-le.
2. Débranche l’alimentation Eurorack avant de connecter le Nano en USB.
3. Dans l’IDE Arduino, installe **Adafruit GFX Library** et **Encoder** de Paul Stoffregen via le gestionnaire de bibliothèques. Accepte les dépendances d’Adafruit GFX.
4. Ouvre [ARYTHMATIK_TriggerRouter.ino](ARYTHMATIK_TriggerRouter.ino) depuis le dossier complet du sketch. Sélectionne **Arduino Nano**, le port USB et le processeur **ATmega328P** ou **ATmega328P (Old Bootloader)** selon ta carte, puis téléverse.

Le fichier **Trigger-Router-Nano.hex** de la release est prévu pour les deux bootloaders. L’outil de flash doit être réglé sur celui de ta carte.

## Impulsions

Une frappe isolée produit une impulsion d’environ 3 ms. Si des frappes se suivent de près sur une même sortie, le firmware peut raccourcir les impulsions à environ 250 µs et ménage environ 250 µs à l’état bas entre elles. Une frappe reçue pendant cet état bas est mise en attente. Chaque sortie peut garder jusqu’à huit frappes en attente. Quand la file est pleine, une frappe supplémentaire est ignorée sur cette sortie.

La durée minimale d’impulsion acceptée dépend du module connecté. Pour des impulsions complètes de 3 ms sur une même sortie, espace les fronts d’au moins 3,25 ms et prévois une marge.

En mode **Interval**, une frappe à la valeur exacte d’un seuil passe à la sortie suivante. **Gap** affiche la mesure en millisecondes entières.
