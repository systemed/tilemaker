/*! \file */ 
#ifndef _PMTILES_H
#define _PMTILES_H

#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "external/pmtiles.hpp"
#include "ordered_batches.h"

struct TileOffset {
	uint64_t offset : 40;
	size_t length : 24;

	TileOffset(uint64_t offset, size_t length) : offset(offset),length(length) { }
	TileOffset();
};

// Maximum number of tiles in a leaf directory
#define LEAF_DIRECTORY_SIZE 10000000
// Combined size of header and root directory (= start of tile data)
#define HEADER_ROOT 16384
// Tile ID at which to start using leaf directories (=z6/0/0)
#define FIRST_LEAF_TILE 1365
// Threshold for using the root directory only
#define ROOT_ONLY 2200
// Maximum size in bytes of tiles considered "tiny" (i.e. potentially repeatable)
#define TINY_LENGTH 100
// Expire the tiny cache when it reaches this size
#define TINY_MAX_SIZE 10000
// PMTiles v3 tile type for MapLibre Tiles (not yet in external/pmtiles.hpp)
#define TILETYPE_MLT 0x6

// A tile waiting to be written: tiny tiles keep their raw data, so that a repeat
// can reuse the earlier copy, and are only compressed if they're written
struct PendingTile {
	uint64_t tileId;
	uint8_t zoom;
	bool isTiny;
	std::string data;	// after writeTile: the bytes flushTile appends to the file (empty if a repeat)
};

class PMTiles { 

public:
	PMTiles();
	virtual ~PMTiles();

	pmtiles::headerv3 header;
	bool isSparse = true;
	uint8_t tileType = pmtiles::TILETYPE_MVT;
	int compressionLevel = 6;	// for tiles; the directories and metadata use the default
	// Write a clustered archive, with the tile data in tile ID order (set before open). Each zoom's
	// tiles come in tile ID order (see tileOrderKey in tilemaker.cpp), but the zooms are interleaved:
	// each zoom's data goes to a temporary file of its own, and close() puts them together.
	bool clustered = false;

	void open(std::string &filename);
	void saveTile(int zoom, int x, int y, std::string &data);
	void close(std::string &metadata);

	// Tiles are written in batch order, so the file doesn't depend on thread scheduling
	OrderedBatches<PendingTile> batches;

private:
	std::ofstream outputStream;
	std::string filename;
	std::vector<std::shared_ptr<void>> laterGarbage;	// freed with the object (see close)
	std::vector<char> outputBuffer;	// a large stream buffer: one thread writes all tiles
	// Tile data past the page cache (O_DIRECT), when the file system allows it - see pmtiles.cpp
	struct DirectWriter;
	std::unique_ptr<DirectWriter> direct;
	uint64_t tileDataEnd = 0;	// bytes of tile data written so far (tellp() costs a flush and a seek per tile)
	uint64_t leafStart = 0;
	uint64_t numTilesWritten = 0;
	uint64_t numTilesAddressed = 0;
	uint64_t numTileEntries = 0;
	std::map<uint64_t, TileOffset> sparseIndex;
	// The dense index (tile id -> offset) in blocks, allocated when their first tile is placed: one
	// vector up to the highest id so far took the planet's whole id range (2.9 GB) as soon as the
	// first tiles of the last Hilbert quarter were written, twice that while it grew, and an extract
	// all of its ids' range. Ids from denseSize on have no tile, nor have those of a missing block.
	static constexpr unsigned DENSE_BLOCK_BITS = 14;
	std::vector<std::unique_ptr<TileOffset[]>> denseIndex;
	uint64_t denseSize = 0;
	std::unordered_map<std::string, TileOffset> tinyCache;
	// Clustered: each zoom's tile data, in a temporary file next to the output. Until close(), the
	// offsets in the index are within the zoom's data, and a repeat only refers to a copy of its own
	// zoom (a copy in a higher zoom would come later in the file).
	struct ZoomData {
		std::string filename;
		std::ofstream stream;
		std::vector<char> buffer;
		uint64_t end = 0;	// bytes written so far
		std::unordered_map<std::string, TileOffset> tinyCache;
	};
	std::vector<std::unique_ptr<ZoomData>> zoomData;	// by zoom, made when its first tile is written
	std::vector<uint64_t> zoomBase;	// close(): where each zoom's data starts within the tile data
	ZoomData &dataOfZoom(unsigned zoom);
	TileOffset inFile(uint64_t tileId, TileOffset offset) const;	// close(): the offset within the tile data
	void joinZoomData();	// close(): copies the zooms' data into the file, in zoom order

	void writeTile(PendingTile &tile);	// with batches.writeMutex() held: places the tile
	void flushTile(PendingTile &tile);	// in the same order, by one thread at a time: writes its bytes
	void appendWithRLE(std::vector<pmtiles::entryv3> &entries, pmtiles::entryv3 &entry);
};

#endif //_PMTILES_H
