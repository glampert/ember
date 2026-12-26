# Displacement sources

The height maps here are from [ambientCG](https://ambientcg.com), released under the Creative
Commons CC0 1.0 Universal license (public domain dedication). No attribution is required; they are
credited anyway.

| Folder | ambientCG asset | Files |
|---|---|---|
| `Bricks113A/` | [Bricks 113 A](https://ambientcg.com/view?id=Bricks113A) | `_1K-JPG_Displacement.jpg` |
| `PavingStones138/` | [Paving Stones 138](https://ambientcg.com/view?id=PavingStones138) | `_1K-JPG_Displacement.jpg` |

Each file is as ambientCG's 1K-JPG download holds it, unmodified (PavingStones138's maps are all
512 × 1024). The same assets' colour and NormalGL maps are bump-cube's
(`samples/bump-cube/assets/`), which displace-cube bakes from there rather than holding copies.
`ember-tex displacement` bakes the height maps at build time (`ember_add_displacement`, D-66).
