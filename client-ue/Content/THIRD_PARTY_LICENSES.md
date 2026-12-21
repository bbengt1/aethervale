# Third-Party Art & Asset Licenses (`/client-ue/Content`)

Per [ADR-0010](../../docs/ADR-0010-ue5-realistic-world-and-character-pipeline.md), every external art
asset committed under `/client-ue/Content/` must be explicitly licensed under **MIT**, **CC0**, or
**CC-BY 4.0** (no Fab/Marketplace EULA-restricted assets), with author, source URL, and license
recorded below.

## Asset Registry

| Path / Component | Description | Author / Source | License |
| --- | --- | --- | --- |
| `Source/AethervaleClient/Private/AethervaleCharacterRigComponent.cpp` | Modular articulated 3D character & creature rigs (Warrior, Mage, Cleric, Training Dummy, Timber Wolf, Wild Boar) with runtime animation state machine, using Unreal Engine built-in Engine Content `/Engine/BasicShapes/*` | Aethervale Project (`bbengt1/aethervale`) | MIT |

*(No external third-party binary meshes or textures have been committed yet; soft-asset override slots under `/Game/Characters/SK_*.SK_*` are supported for future CC0/MIT/CC-BY 4.0 skeletal mesh packs.)*
