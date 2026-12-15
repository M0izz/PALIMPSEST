"""Tests for lineage tracking, diversity calculations, and metric accuracy."""

from palimpsest.genome import default_forager_genome, make_genome
from palimpsest.instruction_set import Instruction, Opcode
from palimpsest.lineage import LineageTracker
from palimpsest.metrics import build_generation_summaries, compute_shannon_diversity
from palimpsest.organism import Organism


def test_lineage_ancestry_depth_and_clades() -> None:
    tracker = LineageTracker()
    g = default_forager_genome()

    f1 = Organism(organism_id=1, parent_id=None, genome=g, energy=20, max_energy=50, max_lifespan=50, x=0, y=0, generation=0)
    f2 = Organism(organism_id=2, parent_id=None, genome=g, energy=20, max_energy=50, max_lifespan=50, x=1, y=0, generation=0)
    c1 = Organism(organism_id=3, parent_id=1, genome=g, energy=15, max_energy=50, max_lifespan=50, x=0, y=0, generation=1, birth_tick=3)
    gc1 = Organism(organism_id=4, parent_id=3, genome=g, energy=15, max_energy=50, max_lifespan=50, x=0, y=1, generation=2, birth_tick=7)

    for org in (f1, f2, c1, gc1):
        tracker.record_organism(org)

    assert tracker.ancestors(4) == [3, 1]
    assert tracker.ancestors(1) == []
    assert tracker.children(1) == (3,)
    assert tracker.children(3) == (4,)
    assert tracker.max_lineage_depth() == 2
    assert tracker.living_founder_clades([2, 3, 4]) == {1: 2, 2: 1}

    f1.kill(tick=10, cause="lifespan_reached")
    tracker.record_death(f1)
    assert tracker.nodes[1].death_tick == 10
    assert tracker.nodes[1].death_cause == "lifespan_reached"


def test_shannon_diversity_and_generation_summaries() -> None:
    unique, ratio, entropy = compute_shannon_diversity(["A", "A", "B", "B"])
    assert unique == 2
    assert ratio == 0.5
    assert abs(entropy - 1.0) < 1e-9

    unique_zero, ratio_zero, ent_zero = compute_shannon_diversity([])
    assert (unique_zero, ratio_zero, ent_zero) == (0, 0.0, 0.0)

    g1 = make_genome([Instruction(Opcode.NOOP, 0)])
    o1 = Organism(1, None, g1, 10, 20, 10, 0, 0, generation=0, age=10, reproduction_count=1)
    o1.kill(10, "lifespan_reached")
    o2 = Organism(2, 1, g1, 12, 20, 10, 0, 0, generation=1, age=3)
    pop_per_gen, summaries = build_generation_summaries([o1, o2])
    assert pop_per_gen == {0: 1, 1: 1}
    assert summaries[0].currently_living == 0
    assert summaries[0].mean_lifespan_deceased == 10.0
    assert summaries[1].currently_living == 1
