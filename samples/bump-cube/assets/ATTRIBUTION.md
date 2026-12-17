# Material sources

The colour and normal maps here are from [ambientCG](https://ambientcg.com), released under the
Creative Commons CC0 1.0 Universal license (public domain dedication). No attribution is required;
they are credited anyway.

| Folder | ambientCG asset | Files |
|---|---|---|
| `Bricks113A/` | [Bricks 113 A](https://ambientcg.com/view?id=Bricks113A) | `_1K-JPG_Color.jpg`, `_1K-JPG_NormalGL.jpg` |
| `PavingStones138/` | [Paving Stones 138](https://ambientcg.com/view?id=PavingStones138) | `_1K-JPG_Color.jpg`, `_1K-JPG_NormalGL.jpg` |
| `DiamondPlate008C/` | [Diamond Plate 008 C](https://ambientcg.com/view?id=DiamondPlate008C) | `_1K-JPG_Color.jpg`, `_1K-JPG_NormalGL.jpg` |

Each file is as ambientCG's 1K-JPG download holds it, unmodified. `ember-tex material` bakes them at
build time (`ember_add_material`, D-64). The normal maps are NormalGL: +y up the image.
