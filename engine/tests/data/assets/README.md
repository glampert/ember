# Unit-test packages

Cooked by `ember_add_package` (engine/tests/CMakeLists.txt) into
`<bin>/packages/ember-unit-tests/{a,b}.epk`, which the asset tests mount as
`data/packages/ember-unit-tests/`. `a` holds a JSON document, a compressible blob (`pattern.bin`:
"ember\0" 2000 times, deflated) and a small one (`bytes.bin`: 0 to 255, stored raw); `b` holds
another `config.json` under the same ID, for the mount-order tests. The blobs are binary (NUL
bytes) so no checkout rewrites their line endings; the tests check the JSON only through its values.
