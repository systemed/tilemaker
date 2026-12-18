/*! \file */
#include "mlt_writer.h"
#include <algorithm>
#include <iostream>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace {

// MLT stores each property as a typed column per layer, and the encoder falls back to a
// string column when a key holds both integers and floats. In MVT every value carries its
// own type, so profiles legitimately mix them (e.g. AttributeInteger and AttributeNumeric
// for the same key). Promote the integers to double so such columns stay numeric.
void widenMixedNumericColumns(mlt::Encoder::Layer& layer) {
	constexpr uint8_t SEEN_INT = 1, SEEN_FLOAT = 2;
	std::unordered_map<std::string_view, uint8_t> seen;
	for (const auto& feature : layer.features) {
		for (const auto& [key, value] : feature.properties) {
			if (std::holds_alternative<int32_t>(value)) seen[key] |= SEEN_INT;
			else if (std::holds_alternative<float>(value)) seen[key] |= SEEN_FLOAT;
		}
	}

	std::unordered_set<std::string> mixed;
	for (const auto& [key, kinds] : seen) {
		if (kinds == (SEEN_INT | SEEN_FLOAT)) mixed.emplace(key);
	}
	if (mixed.empty()) return;

	for (auto& feature : layer.features) {
		for (const auto& key : mixed) {
			auto it = feature.properties.find(key);
			if (it != feature.properties.end() && std::holds_alternative<int32_t>(it->second)) {
				it->second = static_cast<double>(std::get<int32_t>(it->second));
			}
		}
	}
}

// The encoder only tessellates layers that contain nothing but polygons, and writes other
// layers as they are. Say so once per layer, rather than leave the setting without effect.
void warnIfNotAllPolygons(const mlt::Encoder::Layer& layer) {
	using GeometryType = mlt::Encoder::GeometryType;
	const bool allPolygons = std::all_of(layer.features.begin(), layer.features.end(), [](const auto& f) {
		return f.geometry.type == GeometryType::POLYGON || f.geometry.type == GeometryType::MULTIPOLYGON;
	});
	if (allPolygons) return;

	static std::mutex mutex;
	static std::unordered_set<std::string> warned;
	std::lock_guard<std::mutex> lock(mutex);
	if (warned.insert(layer.name).second)
		std::cerr << "pre_tessellate: layer " << layer.name << " has points or lines in some tiles; "
		          << "these tiles are written without triangles" << std::endl;
}

} // namespace

void encodeMltTile(std::vector<mlt::Encoder::Layer>& layers, const std::vector<bool>& preTessellate,
                   bool includeIds, bool compressed, std::string& output) {
	thread_local const mlt::Encoder encoder;

	auto config = mlt::EncoderConfig::with([&](mlt::EncoderConfig& c) {
		c.includeIds = includeIds;
		// Feature order within a layer carries the profile's ZOrder, so it must be preserved
		c.sortFeatures = false;
		if (compressed) {
			// The encoder's size-driven choices (FSST strings, Morton/Hilbert vertex dictionaries,
			// per-stream integer encodings for geometry) make up most of its time, but once the tile
			// is gzip/deflate compressed they save little or nothing. Encoding geometry with plain
			// varints skips the dictionary candidates entirely.
			c.useFsst = false;
			c.enableMortonEncoding = false;
			c.geometryEncodingOption = mlt::IntegerEncodingOption::PLAIN;
		}
	});

	for (auto& layer : layers) widenMixedNumericColumns(layer);

	if (std::none_of(preTessellate.begin(), preTessellate.end(), [](bool b) { return b; })) {
		std::vector<uint8_t> encoded = encoder.encode(layers, config);
		output.assign(reinterpret_cast<const char*>(encoded.data()), encoded.size());
		return;
	}

	// Pre-tessellation is an encoder setting for the whole call, so encode the layers one by
	// one. A tile is the layers' encodings one after the other, so the result is the same as
	// encoding them together.
	output.clear();
	std::vector<mlt::Encoder::Layer> one(1);
	for (std::size_t i = 0; i < layers.size(); i++) {
		config.preTessellate = preTessellate[i];
		if (config.preTessellate) warnIfNotAllPolygons(layers[i]);
		one[0] = std::move(layers[i]);
		std::vector<uint8_t> encoded = encoder.encode(one, config);
		output.append(reinterpret_cast<const char*>(encoded.data()), encoded.size());
		layers[i] = std::move(one[0]);
	}
}
