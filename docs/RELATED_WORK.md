# Related-work review ledger

Initial primary-source inspection: 2026-10-07. This is a starting ledger, not an
exhaustive literature review or confirmation of a first-of-its-kind contribution.
Faculty approval confirms project scope; novelty must be supported separately.

## Working comparison

| Source | Evidence inspected | Implication for AdaptiveCore |
| --- | --- | --- |
| [Morphtree: a polymorphic main-memory learned index for dynamic workloads, The VLDB Journal 33, 1065–1084 (2024)](https://link.springer.com/article/10.1007/s00778-023-00823-y) | Publisher abstract and bibliographic record: a learned inner tree and workload-driven transformation of data-layer node layouts. First published online December 2023; the journal volume is 2024. Full text was not available through the inspected preview. | Primary motivation specified by the user. Distinguish internal structural adaptation from complete B+Tree/PGM replacement; do not reproduce its index or attribute unverified protocol details to it. |
| [Online reorganization of databases, 2009](https://research.ibm.com/publications/online-reorganization-of-databases) | The publication abstract discusses online copying, differential files, and physical conversions, including B+Tree/linear-hash conversion. | Online representation changes and cross-family conversion in general cannot be claimed as new. Review the complete article and its references. |
| [US12287771B2](https://patents.google.com/patent/US12287771B2/en) | The description discusses point-in-time B+Tree compaction, background rebuilding while writes continue, and change-feed infrastructure. | A close mechanism comparison is needed. This ledger makes no patentability or legal conclusion. |
| [Adaptive Hybrid Indexes, SIGMOD 2022](https://people.iiis.tsinghua.edu.cn/~huanchen/publications/ahi-sigmod22.pdf) | Abstract and introductory design: runtime, access-driven encoding migrations within hybrid B+Trees and tries. | Distinguish complete index-family replacement from node/encoding adaptation. Runtime migration itself is established. |
| [ALEX, SIGMOD 2020](https://arxiv.org/abs/1905.08898) | The authors' abstract describes an updatable adaptive learned index for mixed operations. | Distinguish migration infrastructure from learned-index internal adaptation. Do not claim a new learned index. |
| [PGM-index project and paper](https://pgm.di.unipi.it/) | Official construction description and static/dynamic complexity documentation. | Our educational implementation is not equivalent to the official PGM implementation. Its construction cost must not be generalized to PGM. |
| [LOFT, EuroSys 2025](https://csyhua.github.io/csyhua/hua-eurosys2025.pdf) | Abstract and introduction describe lock-free operations, shadow-node retraining, and workload-aware retraining. | Background learned-index maintenance without blocking clients is not new. Compare granularity, lifetime safety, and cancellation. |
| [LINE, SIGMOD 2026](https://www.shimin-chen.com/papers/LINE-pacmmod26.pdf) | Abstract and section 4.3 describe group-wise migration for leaf structure changes and concurrent operations. | Incremental migration to reduce tail latency is established inside learned indexes. Include this recent work in the comparison. |

## Review before fixing the paper's novelty wording

Read full mechanisms and follow relevant citations. For each work, record exact
sections supporting the following properties, with `unknown` rather than `no`
when the available evidence is insufficient:

- Complete B+Tree/learned-family replacement versus internal reorganization.
- Both directions versus one direction.
- Continued reads and writes, and the actual synchronization model.
- Snapshot capture, replay ordering, cutover, and reclamation.
- Cancellation during build or catch-up and associated costs.
- Limits on backlog, memory, and foreground pauses.
- Experimental convergence analysis and direction asymmetry.

Related-work coverage does not require implementing every published system as a
baseline. Implementation baselines are selected for the specific claims, with
their code availability, semantics, and hardware requirements recorded.

## Provisional contribution wording

AdaptiveCore investigates a consistency-preserving, cancellable migration
protocol between classical and learned index implementations and characterizes
its trade-offs under concurrent and changing workloads. The paper will identify
where its protocol or evaluation differs from prior work after the full review.

Do not state that no previous runtime index switching, background construction,
or heterogeneous migration exists. A small search cannot establish absence.
