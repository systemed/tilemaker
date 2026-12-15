#ifndef _TILE_DATA_BASE_H
#define _TILE_DATA_BASE_H

#include <cstdint>
#include "output_object.h"

#define TILE_DATA_ID_SIZE 34

// We cluster output objects by z6 tile
#define CLUSTER_ZOOM 6
#define CLUSTER_ZOOM_WIDTH (1 << CLUSTER_ZOOM)
#define CLUSTER_ZOOM_AREA (CLUSTER_ZOOM_WIDTH * CLUSTER_ZOOM_WIDTH)

// The position of tile (x, y) along the Hilbert curve through the 2^zoom x 2^zoom tiles of a zoom,
// as in PMTiles tile IDs (tile ID = the tiles of all lower zooms + this). A tile's children follow
// one another, and their positions are the parent's times 4 plus 0..3: depth-first in this order,
// each zoom's tiles come in tile ID order.
inline uint64_t hilbertIndex(unsigned zoom, uint32_t x, uint32_t y) {
	uint64_t d = 0;
	int64_t tx = x, ty = y;
	for (int64_t s = (int64_t(1) << zoom) / 2; s > 0; s /= 2) {
		const int64_t rx = (tx & s) > 0, ry = (ty & s) > 0;
		d += uint64_t(s) * uint64_t(s) * uint64_t((3 * rx) ^ ry);
		if (ry == 0) {
			if (rx == 1) { tx = s - 1 - tx; ty = s - 1 - ty; }
			const int64_t t = tx; tx = ty; ty = t;
		}
	}
	return d;
}

// The tile at position d along the Hilbert curve of a zoom (the inverse of hilbertIndex)
inline void hilbertCoords(unsigned zoom, uint64_t d, uint32_t &x, uint32_t &y) {
	int64_t tx = 0, ty = 0;
	uint64_t t = d;
	for (int64_t s = 1; s < (int64_t(1) << zoom); s *= 2) {
		const int64_t rx = 1 & (t / 2), ry = 1 & (t ^ rx);
		if (ry == 0) {
			if (rx == 1) { tx = s - 1 - tx; ty = s - 1 - ty; }
			const int64_t u = tx; tx = ty; ty = u;
		}
		tx += s * rx;
		ty += s * ry;
		t /= 4;
	}
	x = uint32_t(tx); y = uint32_t(ty);
}

// The z6 tiles are written in Hilbert order: a z6 tile's rank is its position in that order
inline int64_t z6Rank(uint32_t z6x, uint32_t z6y) { return int64_t(hilbertIndex(CLUSTER_ZOOM, z6x, z6y)); }
inline void z6AtRank(int64_t rank, uint32_t &z6x, uint32_t &z6y) { hilbertCoords(CLUSTER_ZOOM, uint64_t(rank), z6x, z6y); }

// TileDataSource indexes which tiles have objects in them. The indexed zoom
// is at most z14; we'll clamp to z14 if the base zoom is higher than z14.
//
// As a result, we need at most 15 bits to store an X/Y coordinate. For efficiency,
// we bucket the world into 4,096 z6 tiles, which each contain some number of 
// z14 objects. This lets us use only 8 bits to store an X/Y coordinate.
//
// Because index zoom is lower than base zoom in the case where base zoom is
// z15+, we'll get false positives when looking up objects in the index,
// since, e.g., a single z14 tile covers 4 z15 tiles.
//
// This is OK: when writing the z15 tile, there's a clipping step that will filter
// out the false positives.
typedef uint8_t Z6Offset;

struct OutputObjectXY {
	OutputObject oo;
	Z6Offset x;
	Z6Offset y;
};

struct OutputObjectXYID {
	OutputObject oo;
	Z6Offset x;
	Z6Offset y;
	uint64_t id;
};

#endif //_TILE_DATA_BASE_H 