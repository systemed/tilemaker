#include <iostream>
#include "external/minunit.h"
#include "external/pmtiles.hpp"
#include "tile_data_base.h"

// hilbertIndex is the position within the zoom of the PMTiles tile ID, and hilbertCoords its inverse
MU_TEST(test_hilbert_matches_pmtiles) {
	for (unsigned zoom = 0; zoom <= 8; zoom++) {
		const uint64_t first = pmtiles::zxy_to_tileid(zoom, 0, 0) - hilbertIndex(zoom, 0, 0);
		for (uint32_t x = 0; x < (1u << zoom); x++) {
			for (uint32_t y = 0; y < (1u << zoom); y++) {
				const uint64_t d = hilbertIndex(zoom, x, y);
				mu_check(pmtiles::zxy_to_tileid(zoom, x, y) == first + d);
				uint32_t cx, cy;
				hilbertCoords(zoom, d, cx, cy);
				mu_check(cx == x && cy == y);
			}
		}
	}
}

// A tile's children have the parent's position times 4 plus 0..3, so that depth-first in this order
// each zoom's tiles come in tile ID order (see tileOrderKey in tilemaker.cpp)
MU_TEST(test_hilbert_children_follow_parent) {
	for (unsigned zoom = 1; zoom <= 8; zoom++)
		for (uint32_t x = 0; x < (1u << zoom); x++)
			for (uint32_t y = 0; y < (1u << zoom); y++)
				mu_check(hilbertIndex(zoom, x, y) >> 2 == hilbertIndex(zoom - 1, x >> 1, y >> 1));
	// and at high zooms
	for (unsigned zoom = 9; zoom <= 22; zoom++) {
		for (uint32_t k = 0; k < 2000; k++) {
			const uint32_t x = (k * 2654435761u) & ((1u << zoom) - 1), y = (k * 40503u + 7) & ((1u << zoom) - 1);
			const uint64_t d = hilbertIndex(zoom, x, y);
			mu_check(d >> 2 == hilbertIndex(zoom - 1, x >> 1, y >> 1));
			uint32_t cx, cy;
			hilbertCoords(zoom, d, cx, cy);
			mu_check(cx == x && cy == y);
		}
	}
}

MU_TEST(test_z6_rank) {
	bool seen[CLUSTER_ZOOM_AREA] = { false };
	for (uint32_t x = 0; x < CLUSTER_ZOOM_WIDTH; x++) {
		for (uint32_t y = 0; y < CLUSTER_ZOOM_WIDTH; y++) {
			const int64_t rank = z6Rank(x, y);
			mu_check(rank >= 0 && rank < CLUSTER_ZOOM_AREA);
			mu_check(!seen[rank]);
			seen[rank] = true;
			uint32_t rx, ry;
			z6AtRank(rank, rx, ry);
			mu_check(rx == x && ry == y);
		}
	}
}

MU_TEST_SUITE(test_suite_tile_order) {
	MU_RUN_TEST(test_hilbert_matches_pmtiles);
	MU_RUN_TEST(test_hilbert_children_follow_parent);
	MU_RUN_TEST(test_z6_rank);
}

int main() {
	MU_RUN_SUITE(test_suite_tile_order);
	MU_REPORT();
	return MU_EXIT_CODE;
}
