# Trigger Looper Changelog

[English](#english) · [Français](#français) · [GitHub Releases](https://github.com/s0ca/A-RYTH-MATIK_CFW/releases)

## English

GitHub Actions builds the ATmega328P firmware for both Nano bootloader settings and checks that they produce the same HEX. On `main`, CI rebuilds the latest release tag and the candidate commit on the same runner, using the same toolchain and build paths. A successful build adds a downloadable candidate HEX to the workflow run. CI publishes the next patch release with English and French notes when the two rebuilt HEX files differ. Formatting and documentation changes that leave the compiled firmware identical only produce the workflow artifact. If several pushes arrive in quick succession, the current tip of `main` is the release candidate.

Release notes are generated from commits that touch the firmware. Add these optional trailers to the end of a commit message to provide both translations.

```text
Changelog-EN: Add a shortcut for the pattern editor.
Changelog-FR: Ajoute un raccourci vers l’éditeur de pattern.
```

For either language without a trailer, the release uses the commit title. New entries are available on [GitHub Releases](https://github.com/s0ca/A-RYTH-MATIK_CFW/releases).

### v1.1.0

- Independent A/B lengths from 1 to 32 steps, with two OLED pages of 16 steps.
- A/B switches and fills wait for step 1 of the full loop. Older saves migrate as 16-step patterns.

### v1.0.0

- Six tracks with step editing, overdub and undo, A/B fills, ratchets, and live mutes.
- English OLED interface and persistent encoder direction.

## Français

GitHub Actions compile le firmware ATmega328P pour les deux réglages de bootloader du Nano et vérifie qu’ils produisent le même HEX. Sur `main`, la CI recompile le dernier tag de release et le commit candidat sur le même runner, avec la même chaîne de compilation et les mêmes chemins. Une compilation réussie met le HEX candidat à disposition dans les artefacts du workflow. La CI publie la prochaine version patch avec des notes en anglais et en français quand les deux HEX recompilés diffèrent. Si le formatage ou la documentation laissent le binaire identique, seul l’artefact du workflow est produit. Si plusieurs mises à jour se suivent rapidement, la CI retient la version courante de `main` pour la publication.

Les notes de release sont générées à partir des commits qui touchent au firmware. Pour fournir les deux traductions, ajoute les lignes facultatives `Changelog-EN` et `Changelog-FR` en fin de message de commit, comme dans l’exemple anglais. Sans traduction pour une langue, les notes reprennent le titre du commit. Les nouvelles entrées sont dans les [releases GitHub](https://github.com/s0ca/A-RYTH-MATIK_CFW/releases).

### v1.1.0

- Longueurs A/B indépendantes de 1 à 32 pas et deux pages de 16 pas sur l’OLED.
- Les bascules A/B et les fills attendent le pas 1 de la boucle entière. Les anciennes sauvegardes sont reprises à 16 pas.

### v1.0.0

- Six pistes avec édition pas à pas, overdub et undo, fills A/B, ratchets et mutes en live.
- Interface OLED en anglais et sens de l’encodeur sauvegardé.
