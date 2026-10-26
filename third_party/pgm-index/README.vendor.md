# Vendored official PGM-index headers

These files are third-party code authored upstream, not AdaptiveCore algorithms.

- Project: [gvinciguerra/PGM-index](https://github.com/gvinciguerra/PGM-index)
- Exact revision: `c6fcf3d34e55eb0061b01e2f49dfcbdb711f1407`
- Source archive: <https://codeload.github.com/gvinciguerra/PGM-index/tar.gz/c6fcf3d34e55eb0061b01e2f49dfcbdb711f1407>
- Archive SHA-256: `fab5e806ab225a850d2aa17be5c7fa26cec265906978b1733c4b06d23482905d`

`include/pgm/pgm_index_dynamic.hpp`, `include/pgm/pgm_index.hpp`,
`include/pgm/piecewise_linear_model.hpp` and `LICENSE` are copied byte-for-byte
from that revision. No upstream file is patched. `UPSTREAM.json` records their
hashes, the exact revision and the additional license source. The archive has no
NOTICE file. Original copyright, license and attribution comments remain intact.

Upstream is licensed under Apache-2.0; its full license is preserved as `LICENSE`.
The dynamic header credits its adapted LoserTree implementation to TLX, STXXL
and MCSTL under the Boost Software License 1.0. That attribution is preserved;
`LICENSE-BOOST-1.0.txt` additionally preserves the license text from
<https://www.boost.org/LICENSE_1_0.txt>.

Original paper: Paolo Ferragina and Giorgio Vinciguerra, “The PGM-index: a
fully-dynamic compressed learned index with provable worst-case bounds,”
PVLDB 13(8), 1162–1175, 2020. [DOI](https://doi.org/10.14778/3389133.3389135).
Project website: <https://pgm.di.unipi.it/>.

Only this include closure is vendored. No upstream build system, tests, tuner,
benchmarks or unrelated optional indexes are built. AdaptiveCore's CMake build
does not contact the network. Replacement or updating requires an explicit
revision change, new hashes and renewed compatibility validation; do not track
a floating branch in a build.

See [the adapter documentation](../../docs/OFFICIAL_PGM_ADAPTER.md) for the
configuration, semantic mapping, compiler requirements and evidence boundaries.
