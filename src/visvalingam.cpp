#include "geom.h"
#include "visvalingam.h"
#include <iostream>

// Adapted from
// https://github.com/paulmach/orb/blob/dcade4901baea0727377ccf7c4aab2addd92d152/simplify/visvalingam.go
// and from
// https://github.com/felt/tippecanoe/blob/main/visvalingam.cpp

// The MIT License (MIT)
//
// Copyright (c) 2017 Paul Mach
//
// Permission is hereby granted, free of charge, to any person obtaining
// a copy of this software and associated documentation files (the
// "Software"), to deal in the Software without restriction, including
// without limitation the rights to use, copy, modify, merge, publish,
// distribute, sublicense, and/or sell copies of the Software, and to
// permit persons to whom the Software is furnished to do so, subject
// to the following conditions:
//
// The above copyright notice and this permission notice shall be
// included in all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
// EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
// MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
// IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR
// ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
// CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
// WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#include <vector>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <limits>


// Stuff to create the priority queue, or min heap.
// Rewriting it here, vs using the std lib, resulted in a 50% performance bump!
//
// Items are referred to by index; the heap stores (area, item) pairs and
// heapPos[item] is the item's slot in the heap. The heap operations (and so
// the tie-breaking between equal areas) are the same as in the original
// pointer-based version.

namespace {

struct visHeapEntry {
	double area;  // triangle area
	int item;     // item index
};

struct visScratch {
	std::vector<visHeapEntry> h;
	std::vector<int> heapPos;  // item -> index in h
	std::vector<int32_t> next; // virtual linked list, -1 = none
	std::vector<int32_t> prev;

	void prepare(size_t numItems) {
		h.clear();
		h.reserve(numItems);
		heapPos.resize(numItems);
		next.resize(numItems);
		prev.resize(numItems);
	}

	// Don't keep huge buffers alive after an unusually large ring.
	void trim() {
		const size_t cap = 1 << 16;
		if (h.capacity() > cap) {
			std::vector<visHeapEntry>().swap(h);
			std::vector<int>().swap(heapPos);
			std::vector<int32_t>().swap(next);
			std::vector<int32_t>().swap(prev);
		}
	}

	void Push(int item, double area) {
		int i = h.size();
		heapPos[item] = i;
		h.push_back(visHeapEntry{area, item});
		up(i);
	}

	visHeapEntry Pop() {
		visHeapEntry removed = h[0];
		visHeapEntry lastItem = h[h.size() - 1];
		h.pop_back();

		if (h.size() > 0) {
			heapPos[lastItem.item] = 0;
			h[0] = lastItem;
			down(0);
		}

		return removed;
	}

	void Update(int item, double area) {
		int i = heapPos[item];
		if (h[i].area > area) {
			// area got smaller
			h[i].area = area;
			up(i);
		} else {
			// area got larger
			h[i].area = area;
			down(i);
		}
	}

	void up(int i) {
		visHeapEntry object = h[i];
		while (i > 0) {
			int up = ((i + 1) >> 1) - 1;
			const visHeapEntry parent = h[up];

			if (parent.area <= object.area) {
				// parent is smaller so we're done fixing up the heap.
				break;
			}

			// swap nodes
			heapPos[parent.item] = i;
			h[i] = parent;

			heapPos[object.item] = up;
			h[up] = object;

			i = up;
		}
	}

	void down(int i) {
		visHeapEntry object = h[i];
		const size_t size = h.size();
		while (1) {
			size_t right = (i + 1) << 1;
			size_t left = right - 1;

			int down = i;
			double childArea = h[down].area;

			// swap with smallest child
			if (left < size && h[left].area < childArea) {
				down = left;
				childArea = h[down].area;
			}

			if (right < size && h[right].area < childArea) {
				down = right;
				childArea = h[down].area;
			}

			// non smaller, so quit
			if (down == i) {
				break;
			}

			// swap the nodes
			const visHeapEntry child = h[down];
			heapPos[child.item] = i;
			h[i] = child;

			heapPos[object.item] = down;
			h[down] = object;

			i = down;
		}
	}
};

thread_local visScratch visTls;

}

template<typename GeometryType>
static double doubleTriangleArea(GeometryType const &ls, int start, int i1, int i2, int i3) {
	Point const &a = ls[i1 + start];
	Point const &b = ls[i2 + start];
	Point const &c = ls[i3 + start];

	return std::abs((b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x()));
}


// The original implementation; visvalingam() below gives the same results
// faster and uses this one for the degenerate cases.
template<typename GeometryType>
static GeometryType visvalingamReference(const GeometryType &ls, double threshold, size_t retain) {
	size_t start = 0;
	size_t end = ls.size(); // - 1;
	int removed = 0;
	threshold *= 2;
	if (ls.empty()) return ls;

	const int n = end - start;
	// Items 0..n-1 are the path points; item n is the list head, which
	// (like the original's separate linkedListStart) refers to point 0.
	const int head = n;
	auto pointIndex = [head](int item) { return item == head ? 0 : item; };

	visScratch &s = visTls;
	s.prepare(n + 1);
	std::vector<int32_t> &next = s.next;
	std::vector<int32_t> &prev = s.prev;

	// build the initial minheap linked list.
	prev[head] = -1;
	s.Push(head, INFINITY);

	{
		int previous = head;
		for (int i = 1; i < n - 1; i++) {
			prev[i] = previous;
			s.Push(i, doubleTriangleArea(ls, start, i - 1, i, i + 1));
			next[previous] = i;
			previous = i;
		}

		// final item
		int endItem = n - 1;
		prev[endItem] = previous;
		next[endItem] = -1;

		next[previous] = endItem;
		s.Push(endItem, INFINITY);
	}

	// run through the reduction process
	while (s.h.size() > 0) {
		visHeapEntry current = s.Pop();
		if (current.area > threshold) {
			break;
		} else if ((end - start) - removed <= retain) {
			break;
		}

		int nextItem = next[current.item];
		int previous = prev[current.item];

		// remove current element from linked list
		next[previous] = nextItem;
		prev[nextItem] = previous;
		removed++;

		// figure out the new areas
		if (prev[previous] != -1) {
			double area = doubleTriangleArea(ls, start,
							 pointIndex(prev[previous]),
							 pointIndex(previous),
							 pointIndex(nextItem));

			area = std::max(area, current.area);
			s.Update(previous, area);
		}

		if (next[nextItem] != -1) {
			double area = doubleTriangleArea(ls, start,
							 pointIndex(previous),
							 pointIndex(nextItem),
							 pointIndex(next[nextItem]));

			area = std::max(area, current.area);
			s.Update(nextItem, area);
		}
	}

	GeometryType output;
	output.reserve(end - start - removed);
	int item = head;
	while (item != -1) {
		output.emplace_back(ls[pointIndex(item) + start]);
		item = next[item];
	}
	s.trim();
	return output;
}

// Faster implementation of the same algorithm. It makes exactly the same
// removals in the same order as visvalingamReference, so its output is the
// same for every input (that is checked against recorded planet inputs):
//  - The heap is the same binary heap. Every operation leaves every slot
//    holding the same (area, item) entry as the reference's operation does,
//    so equal areas are popped in the same order:
//    - sifts move a hole instead of swapping (same final slots);
//    - down(): "the smaller child, the left one on a tie, if it is smaller
//      than the entry" equals the reference's "left if smaller than the
//      entry, then right if smaller than that" (needs NaN-free areas, see
//      the coordinate check below);
//    - Pop() moves the hole along that smaller-child path to a leaf and then
//      lets the last entry rise while its parent is >= it. The areas along
//      the path never decrease, so the entry ends below exactly the path
//      entries smaller than it: the slot the reference's down() gives it.
//      Two levels per step: the grandchild pairs are compared together with
//      the children, then the pair below the chosen child is used;
//    - Update() to an unchanged area moves nothing in the reference either
//      (no child is smaller), so it is skipped;
//    - while the heap is built only Push() runs, so pos[] is filled once
//      after the pushes.
//  - Items are numbered like points (the reference's separate list-head item
//    n becomes item 0, which the reference never uses); only the item numbers
//    in the heap entries change, never a comparison.
//  - The stop tests are made on the heap top before popping it.
//  - Inputs where nothing can be removed (n <= retain, or every initial
//    triangle area above the threshold) return ls without building the heap.
//  - The output is the linked list in order, as in the reference.

namespace {

struct visFastEntry {
	double area;
	int32_t item;
};

struct visFastLink {
	int32_t prev, next; // linked list, -1 = none
};

struct visFastScratch {
	std::vector<visFastEntry> h;
	std::vector<int32_t> pos;    // item -> slot in the heap
	std::vector<visFastLink> link;
	std::vector<double> area;    // initial triangle areas

	void prepare(size_t n) {
		if (pos.size() < n) {
			h.resize(n + 4);
			pos.resize(n);
			link.resize(n);
			area.resize(n);
		}
	}

	// Heap storage starts at an address = 16 (mod 64): the children 2i+1, 2i+2
	// of a slot then share 32 bytes and its four grandchildren a cache line.
	visFastEntry *heapBase() {
		visFastEntry *p = h.data();
		while ((reinterpret_cast<uintptr_t>(p) & 63) != 16) p++;
		return p;
	}

	// Don't keep huge buffers alive after an unusually large ring.
	void trim() {
		if (pos.size() > (1 << 16)) {
			std::vector<visFastEntry>().swap(h);
			std::vector<int32_t>().swap(pos);
			std::vector<visFastLink>().swap(link);
			std::vector<double>().swap(area);
		}
	}
};

thread_local visFastScratch visFastTls;

struct visFastHeap {
	visFastEntry *h;
	int32_t *pos;
	size_t size = 0;

	void up(size_t i, visFastEntry object) {
		while (i > 0) {
			const size_t up = ((i + 1) >> 1) - 1;
			const visFastEntry parent = h[up];
			if (parent.area <= object.area) break;
			h[i] = parent;
			pos[parent.item] = i;
			i = up;
		}
		h[i] = object;
		pos[object.item] = i;
	}

	void down(size_t i, visFastEntry object) {
		while (1) {
			const size_t left = 2 * i + 1;
			if (left >= size) break;
			size_t c = left;
			if (left + 1 < size && h[left + 1].area < h[left].area) c = left + 1;
			const visFastEntry child = h[c];
			if (!(child.area < object.area)) break;
			h[i] = child;
			pos[child.item] = i;
			i = c;
		}
		h[i] = object;
		pos[object.item] = i;
	}

	void Push(int32_t item, double area) {
		up(size++, visFastEntry{area, item});
	}

	// Push without maintaining pos (fixPos() before any other operation).
	void PushBuild(int32_t item, double area) {
		size_t i = size++;
		while (i > 0) {
			const size_t up = ((i + 1) >> 1) - 1;
			if (h[up].area <= area) break;
			h[i] = h[up];
			i = up;
		}
		h[i] = visFastEntry{area, item};
	}

	void fixPos() {
		for (size_t i = 0; i < size; i++) pos[h[i].item] = i;
	}

	void Pop() {
		const visFastEntry object = h[--size];
		if (size == 0) return;
		size_t i = 0;
		while (4 * i + 6 < size) {
			const size_t left = 2 * i + 1;
			const size_t g = 4 * i + 3;
			const size_t c = left + (h[left + 1].area < h[left].area);
			const size_t gl = g + (h[g + 1].area < h[g].area);
			const size_t gr = g + 2 + (h[g + 3].area < h[g + 2].area);
			const size_t gc = c == left ? gl : gr;
			const visFastEntry child = h[c];
			const visFastEntry grandchild = h[gc];
			h[i] = child;
			pos[child.item] = i;
			h[c] = grandchild;
			pos[grandchild.item] = c;
			i = gc;
		}
		while (1) {
			const size_t left = 2 * i + 1;
			if (left >= size) break;
			size_t c = left;
			if (left + 1 < size && h[left + 1].area < h[left].area) c = left + 1;
			const visFastEntry child = h[c];
			h[i] = child;
			pos[child.item] = i;
			i = c;
		}
		while (i > 0) {
			const size_t up = ((i + 1) >> 1) - 1;
			const visFastEntry parent = h[up];
			if (parent.area < object.area) break;
			h[i] = parent;
			pos[parent.item] = i;
			i = up;
		}
		h[i] = object;
		pos[object.item] = i;
	}

	void Update(int32_t item, double area) {
		const size_t i = pos[item];
		if (h[i].area > area) up(i, visFastEntry{area, item});
		else if (h[i].area < area) down(i, visFastEntry{area, item});
	}
};

}

static inline double doubleTriangleArea(const Point &a, const Point &b, const Point &c) {
	return std::abs((b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x()));
}

// Packed variant of visFastHeap for inputs with integral coordinates of
// bounded size (rings in tile coordinates): an entry is one uint64_t, the bit
// pattern of its area with the item number in the low K bits.
//  - For x, y >= 0 (not NaN), x < y as doubles exactly when their bit
//    patterns are in that order as unsigned integers; +infinity included.
//  - With |coordinate| < 2^((50 - K) / 2) every doubled triangle area is an
//    integer below 2^(53 - K) (|area| <= 8 max|c|^2), computed exactly as the
//    same double, and such a double has its K lowest mantissa bits zero, so
//    or-ing the item into them loses nothing (and infinity's are zero too).
//  - "area of a < area of b" is a < (b & ~M) for M = 2^K - 1: the masked
//    patterns differ by at least 2^K when the areas differ, so the item bits
//    of a never change the outcome; for equal areas it is false, as for the
//    doubles.
// So every comparison has the outcome visFastHeap's has, every operation
// moves the same entries to the same slots, and the removals are the same.
namespace {

struct visPackHeap {
	uint64_t *h;
	int32_t *pos;
	uint64_t hi; // ~M
	uint64_t M;
	size_t size = 0;

	bool lt(uint64_t a, uint64_t b) const { return a < (b & hi); } // area(a) < area(b)

	void up(size_t i, uint64_t object) {
		while (i > 0) {
			const size_t up = ((i + 1) >> 1) - 1;
			const uint64_t parent = h[up];
			if (!lt(object, parent)) break; // parent <= object
			h[i] = parent;
			pos[parent & M] = i;
			i = up;
		}
		h[i] = object;
		pos[object & M] = i;
	}

	void down(size_t i, uint64_t object) {
		while (1) {
			const size_t left = 2 * i + 1;
			if (left >= size) break;
			size_t c = left;
			if (left + 1 < size && lt(h[left + 1], h[left])) c = left + 1;
			const uint64_t child = h[c];
			if (!lt(child, object)) break;
			h[i] = child;
			pos[child & M] = i;
			i = c;
		}
		h[i] = object;
		pos[object & M] = i;
	}

	void PushBuild(uint64_t key) {
		size_t i = size++;
		while (i > 0) {
			const size_t up = ((i + 1) >> 1) - 1;
			if (!lt(key, h[up])) break;
			h[i] = h[up];
			i = up;
		}
		h[i] = key;
	}

	void fixPos() {
		for (size_t i = 0; i < size; i++) pos[h[i] & M] = i;
	}

	void Pop() {
		const uint64_t object = h[--size];
		if (size == 0) return;
		size_t i = 0;
		while (4 * i + 6 < size) {
			const size_t left = 2 * i + 1;
			const size_t g = 4 * i + 3;
			const size_t c = left + lt(h[left + 1], h[left]);
			const size_t gl = g + lt(h[g + 1], h[g]);
			const size_t gr = g + 2 + lt(h[g + 3], h[g + 2]);
			const size_t gc = c == left ? gl : gr;
			const uint64_t child = h[c];
			const uint64_t grandchild = h[gc];
			h[i] = child;
			pos[child & M] = i;
			h[c] = grandchild;
			pos[grandchild & M] = c;
			i = gc;
		}
		while (1) {
			const size_t left = 2 * i + 1;
			if (left >= size) break;
			size_t c = left;
			if (left + 1 < size && lt(h[left + 1], h[left])) c = left + 1;
			const uint64_t child = h[c];
			h[i] = child;
			pos[child & M] = i;
			i = c;
		}
		while (i > 0) {
			const size_t up = ((i + 1) >> 1) - 1;
			const uint64_t parent = h[up];
			if (lt(parent, object)) break;
			h[i] = parent;
			pos[parent & M] = i;
			i = up;
		}
		h[i] = object;
		pos[object & M] = i;
	}

	// areaBits: bit pattern of the new area
	void Update(int32_t item, uint64_t areaBits) {
		const size_t i = pos[item];
		const uint64_t cur = h[i] & hi;
		if (cur > areaBits) up(i, areaBits | uint64_t(item));
		else if (cur < areaBits) down(i, areaBits | uint64_t(item));
	}
};

struct visPackScratch {
	std::vector<uint64_t> h;
	std::vector<int32_t> pos;
	std::vector<visFastLink> link;

	void prepare(size_t n) {
		if (pos.size() < n) {
			h.resize(n + 8);
			pos.resize(n);
			link.resize(n);
		}
	}
	// heap storage at an address = 8 (mod 64): the children 2i+1, 2i+2 of a
	// slot share 16 bytes, its grandchildren 32 and great-grandchildren a line
	uint64_t *heapBase() {
		uint64_t *p = h.data();
		while ((reinterpret_cast<uintptr_t>(p) & 63) != 8) p++;
		return p;
	}
	void trim() {
		if (pos.size() > (1 << 16)) {
			std::vector<uint64_t>().swap(h);
			std::vector<int32_t>().swap(pos);
			std::vector<visFastLink>().swap(link);
		}
	}
};

thread_local visPackScratch visPackTls;

inline uint64_t visBits(double d) { uint64_t u; std::memcpy(&u, &d, 8); return u; }
inline double visDouble(uint64_t u) { double d; std::memcpy(&d, &u, 8); return d; }

}

// The same reduction as in visvalingamRun() below with visPackHeap; area[] holds
// the initial doubled areas, threshold is already doubled, K as above. Returns
// the linked list of the remaining points (from item 0).
template<typename GeometryType>
static const visFastLink *visvalingamPacked(const GeometryType &ls, double threshold, size_t retain, const double *area, unsigned K) {
	const size_t n = ls.size();
	visPackScratch &s = visPackTls;
	s.prepare(n);
	const Point *p = &ls[0];
	visFastLink *link = s.link.data();
	const uint64_t M = (uint64_t(1) << K) - 1;
	visPackHeap heap{s.heapBase(), s.pos.data(), ~M, M};
	const int32_t endItem = n - 1;
	const uint64_t inf = visBits(INFINITY);
	heap.PushBuild(inf | 0);
	for (size_t i = 1; i < n - 1; i++) heap.PushBuild(visBits(area[i]) | uint64_t(i));
	heap.PushBuild(inf | uint64_t(endItem));
	heap.fixPos();
	for (int32_t i = 0; i <= endItem; i++) link[i] = visFastLink{i - 1, i + 1};
	link[endItem].next = -1;

	size_t removed = 0;
	while (heap.size > 0) {
		const uint64_t current = heap.h[0];
		const uint64_t currentArea = current & ~M;
		if (visDouble(currentArea) > threshold) break;
		if (n - removed <= retain) break;
		heap.Pop();

		const int32_t item = int32_t(current & M);
		const visFastLink cl = link[item];
		const int32_t nextItem = cl.next;
		const int32_t prevItem = cl.prev;
		const int32_t prevPrev = link[prevItem].prev;
		const int32_t nextNext = link[nextItem].next;
		link[prevItem].next = nextItem;
		link[nextItem].prev = prevItem;
		removed++;

		// max of the areas = max of the bit patterns
		if (prevPrev != -1) {
			const uint64_t a = visBits(doubleTriangleArea(p[prevPrev], p[prevItem], p[nextItem]));
			heap.Update(prevItem, std::max(a, currentArea));
		}
		if (nextNext != -1) {
			const uint64_t a = visBits(doubleTriangleArea(p[prevItem], p[nextItem], p[nextNext]));
			heap.Update(nextItem, std::max(a, currentArea));
		}
	}

	return link;
}

// Runs the reduction. Returns the linked list of the remaining points (from
// item 0, in the thread's scratch space; visTrim() when done with it), or
// nullptr with status 0 when nothing is removed, 2 when the caller must use
// visvalingamReference.
template<typename GeometryType>
static const visFastLink *visvalingamRun(const GeometryType &ls, double threshold, size_t retain, int &status) {
	const size_t n = ls.size();
	status = 2;
	// Fewer than 3 points or retain < 2 (the reference's list head / end item
	// handling differs there), or coordinates so large that an area could
	// overflow to NaN (with |coordinate| <= 1e100 all areas are finite, which
	// the heap above needs).
	if (n < 3 || retain < 2) return nullptr;
	// K: bits for the item numbers 0..n-1 in visPackHeap; packable: every
	// coordinate is an integer of absolute value below lim (see visPackHeap)
	unsigned K = 1;
	while ((size_t(1) << K) < n) K++;
	// (small inputs are faster without it: the check costs more than it saves)
	bool packable = n >= 16 && K <= 40;
	if (packable) {
		const double lim = std::ldexp(1.0, (50 - int(K)) / 2);
		for (const Point &q : ls) {
			const double ax = std::abs(q.x()), ay = std::abs(q.y());
			// the conversions only see values in [-1, lim)
			const double cx = ax < lim ? ax : -1.0, cy = ay < lim ? ay : -1.0;
			if (!(double(int64_t(cx)) == ax && double(int64_t(cy)) == ay)) { packable = false; break; }
		}
	}
	// (packable implies every |coordinate| < lim <= 2^25)
	if (!packable) {
		bool small = true;
		for (const Point &q : ls) small &= std::abs(q.x()) <= 1e100 && std::abs(q.y()) <= 1e100;
		if (!small) return nullptr;
	}
	status = 0;
	threshold *= 2;
	// n <= retain: the first pop stops the reduction (by its area or by the
	// retain test), nothing is removed.
	if (n <= retain) return nullptr;

	visFastScratch &s = visFastTls;
	s.prepare(n);
	const Point *p = &ls[0];

	// If every initial area exceeds the threshold, so does the heap minimum
	// (the list head and end have area infinity, and the threshold is below
	// some finite area): the first pop stops the reduction.
	double *area = s.area.data();
	bool allAbove = true;
	for (size_t i = 1; i < n - 1; i++) {
		area[i] = doubleTriangleArea(p[i - 1], p[i], p[i + 1]);
		allAbove &= area[i] > threshold;
	}
	if (allAbove) return nullptr;
	status = 1;
	if (packable) return visvalingamPacked(ls, threshold, retain, area, K);

	// Item 0 is the list head (point 0), items 1..n-1 the other points, pushed
	// in the reference's order: head, 1..n-2, end.
	visFastLink *link = s.link.data();
	visFastHeap heap{s.heapBase(), s.pos.data()};
	const int32_t endItem = n - 1;
	heap.PushBuild(0, INFINITY);
	for (size_t i = 1; i < n - 1; i++) heap.PushBuild(i, area[i]);
	heap.PushBuild(endItem, INFINITY);
	heap.fixPos();
	for (int32_t i = 0; i <= endItem; i++) link[i] = visFastLink{i - 1, i + 1};
	link[endItem].next = -1;

	// The head and end are never popped: they have area infinity, all other
	// areas are finite, so when they are the minimum only they are left and
	// the retain test (2 <= retain) stops first.
	size_t removed = 0;
	while (heap.size > 0) {
		const visFastEntry current = heap.h[0];
		if (current.area > threshold) break;
		if (n - removed <= retain) break;
		heap.Pop();

		const visFastLink cl = link[current.item];
		const int32_t nextItem = cl.next;
		const int32_t prevItem = cl.prev;
		const int32_t prevPrev = link[prevItem].prev;
		const int32_t nextNext = link[nextItem].next;
		link[prevItem].next = nextItem;
		link[nextItem].prev = prevItem;
		removed++;

		if (prevPrev != -1) {
			const double a = doubleTriangleArea(p[prevPrev], p[prevItem], p[nextItem]);
			heap.Update(prevItem, std::max(a, current.area));
		}
		if (nextNext != -1) {
			const double a = doubleTriangleArea(p[prevItem], p[nextItem], p[nextNext]);
			heap.Update(nextItem, std::max(a, current.area));
		}
	}

	return link;
}

static void visTrim() {
	visFastTls.trim();
	visPackTls.trim();
}

template<typename GeometryType>
GeometryType visvalingam(const GeometryType &ls, double threshold, size_t retain) {
	int status;
	const visFastLink *link = visvalingamRun(ls, threshold, retain, status);
	if (status == 2) return visvalingamReference(ls, threshold, retain);
	if (status == 0) return ls;
	size_t m = 0;
	for (int32_t item = 0; item != -1; item = link[item].next) m++;
	GeometryType output;
	output.reserve(m);
	for (int32_t item = 0; item != -1; item = link[item].next) output.emplace_back(ls[item]);
	visTrim();
	return output;
}

// As visvalingam(), on ls itself: the remaining points are moved to the front
// (they keep their order, so each one moves to an index <= its own).
template<typename GeometryType>
static void visvalingamInPlace(GeometryType &ls, double threshold, size_t retain) {
	int status;
	const visFastLink *link = visvalingamRun(ls, threshold, retain, status);
	if (status == 2) { ls = visvalingamReference(ls, threshold, retain); return; }
	if (status == 0) return;
	size_t m = 0;
	for (int32_t item = 0; item != -1; item = link[item].next) ls[m++] = ls[item];
	ls.resize(m);
	visTrim();
}

Linestring simplifyVis(const Linestring &ls, double max_distance) {
	if (ls.size()<3) return ls;
	bool isClosed = ls[0].x()==ls[ls.size()-1].x() && ls[0].y()==ls[ls.size()-1].y();
	double threshold = max_distance * max_distance * 4;
	return visvalingam(ls, threshold, isClosed ? 3 : 2);
}
Polygon simplifyVis(const Polygon &p, double max_distance) { 
	Polygon output;
	double threshold = max_distance * max_distance * 4;
	output.outer() = visvalingam(p.outer(), threshold, 4);
	output.inners().reserve(p.inners().size());
	for (const auto &ring : p.inners()) {
		output.inners().emplace_back(visvalingam(ring, threshold, 4));
	}
	return output;
}
MultiPolygon simplifyVis(const MultiPolygon &mp, double max_distance) {
	bool allValid;
	return simplifyVis(mp, max_distance, allValid);
}
// allValid: set to repair_multi_polygon's result, i.e. true when every polygon
// of the output is individually valid.
MultiPolygon simplifyVis(const MultiPolygon &mp, double max_distance, bool &allValid) {
	MultiPolygon output = mp;
	simplifyVisInPlace(output, max_distance, allValid);
	return output;
}

// ---------------
// Visvalingam that keeps the rings from crossing each other
//
// The same reduction as visvalingamReference, over all rings of the
// multipolygon at once (one heap), with one more condition for removing a
// point B between A and C: the new edge A-C must not touch any other edge
// (except where it shares an end point with it and doesn't fold back along it),
// and no vertex may lie strictly inside the triangle A-B-C. Then no edge
// crosses another one afterwards that didn't cross it before, and no ring is
// moved across a vertex of another ring, so a valid multipolygon stays valid.
// A point whose removal fails the test stays, until one of its neighbours is
// removed and it is tried again with its new triangle.
//
// Testing every removal costs several times the plain simplification, and only
// few removals fail, so the rings are first simplified each on its own. Where
// that changes the topology (an edge touches another, or the points an edge
// replaced enclosed a vertex, which so changes sides), those points are put
// back and simplified again with the test, all other points kept. That repeats
// while it uncovers new conflicts, and after a few rounds all points are
// simplified again with the test.
//
// The edges are found with a uniform grid over the multipolygon's envelope: an
// edge is in the grid cells its box covers, with the box, so that most edges
// near the triangle are passed over without reading their points. The two
// edges a removal replaces leave the grid and the new one enters it.
// The tests are exact for the integer tile coordinates this is used with.

namespace {

struct visTopoScratch {
	std::vector<Point> pt;
	std::vector<visFastLink> link;
	std::vector<int32_t> ringOf;
	std::vector<int32_t> remaining; // points left, per ring
	std::vector<Ring*> rings;
	std::vector<Ring> plain; // per ring: its plain simplification, if known (else empty)
	std::vector<int32_t> ringStart;
	std::vector<char> inHeap;
	std::vector<char> active;       // points the current pass may remove
	std::vector<char> checked;      // edges (by their first point) made by a checked pass, or not simplified
	std::vector<int32_t> conflicts; // edges (by their first point)
	std::vector<int32_t> edges;     // the edges, when there are too few for the grid
	std::vector<visFastEntry> h;
	std::vector<int32_t> pos;
	// A grid cell's edges: the edge's box (rounded outwards to floats) and number
	struct CellEntry { float x0, y0, x1, y1; int32_t g; };
	std::vector<std::vector<CellEntry>> cells;

	void trim() {
		if (pt.size() > (1 << 16)) {
			std::vector<Point>().swap(pt);
			std::vector<visFastLink>().swap(link);
			std::vector<int32_t>().swap(ringOf);
			std::vector<char>().swap(inHeap);
			std::vector<char>().swap(active);
			std::vector<char>().swap(checked);
			std::vector<int32_t>().swap(conflicts);
			std::vector<int32_t>().swap(edges);
			std::vector<Ring>().swap(plain);
			std::vector<visFastEntry>().swap(h);
			std::vector<int32_t>().swap(pos);
			std::vector<std::vector<CellEntry>>().swap(cells);
		}
	}
};

// d rounded down / up to a float
inline float visFloatDown(double d) { float f = float(d); return double(f) > d ? std::nextafter(f, -INFINITY) : f; }
inline float visFloatUp(double d) { float f = float(d); return double(f) < d ? std::nextafter(f, INFINITY) : f; }

thread_local visTopoScratch visTopoTls;

inline double visOrient(const Point &a, const Point &b, const Point &c) {
	return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
}
inline int visSign(double v) { return (v > 0) - (v < 0); }
inline bool visSame(const Point &a, const Point &b) { return a.x() == b.x() && a.y() == b.y(); }
// p, known to be on the line a-b, is on the segment a-b
inline bool visOnSegment(const Point &a, const Point &b, const Point &p) {
	return std::min(a.x(), b.x()) <= p.x() && p.x() <= std::max(a.x(), b.x()) &&
	       std::min(a.y(), b.y()) <= p.y() && p.y() <= std::max(a.y(), b.y());
}
// The closed segments p1-p2 and q1-q2 have a point in common
bool visSegmentsMeet(const Point &p1, const Point &p2, const Point &q1, const Point &q2) {
	const int d1 = visSign(visOrient(q1, q2, p1)), d2 = visSign(visOrient(q1, q2, p2));
	const int d3 = visSign(visOrient(p1, p2, q1)), d4 = visSign(visOrient(p1, p2, q2));
	if (d1 * d2 < 0 && d3 * d4 < 0) return true;
	return (d1 == 0 && visOnSegment(q1, q2, p1)) || (d2 == 0 && visOnSegment(q1, q2, p2)) ||
	       (d3 == 0 && visOnSegment(p1, p2, q1)) || (d4 == 0 && visOnSegment(p1, p2, q2));
}

// Removing B (the new edge A-C) is blocked by the edge q1-q2
bool visBlocks(const Point &A, const Point &B, const Point &C, int orientABC, const Point &q1, const Point &q2) {
	// The new edge A-C
	const Point *x = nullptr, *y = nullptr, *z = nullptr; // shared end point, q's other end, A-C's other end
	if (visSame(q1, A)) { x = &A; y = &q2; z = &C; }
	else if (visSame(q1, C)) { x = &C; y = &q2; z = &A; }
	else if (visSame(q2, A)) { x = &A; y = &q1; z = &C; }
	else if (visSame(q2, C)) { x = &C; y = &q1; z = &A; }
	if (x) {
		// Segments that share an end point and aren't on one line meet only there.
		// On one line, they overlap when the other ends are on the same side.
		if (visOrient(A, C, *y) == 0 &&
		    (y->x() - x->x()) * (z->x() - x->x()) + (y->y() - x->y()) * (z->y() - x->y()) > 0) return true;
	} else if (visSegmentsMeet(A, C, q1, q2)) return true;

	// A vertex strictly inside the triangle A-B-C
	if (orientABC != 0) {
		for (const Point *q : { &q1, &q2 }) {
			if (visSign(visOrient(A, B, *q)) == orientABC && visSign(visOrient(B, C, *q)) == orientABC &&
			    visSign(visOrient(C, A, *q)) == orientABC) return true;
		}
	}
	return false;
}

}

// Simplifies the rings in s.rings together
static void visTopoRun(visTopoScratch &s, double max_distance) {
	const double threshold = max_distance * max_distance * 8; // doubled areas, as visvalingamRun

	// All rings' points in one array; a ring's first and last points are kept
	s.ringStart.clear();
	s.pt.clear();
	for (Ring *r : s.rings) {
		s.ringStart.push_back(s.pt.size());
		s.pt.insert(s.pt.end(), r->begin(), r->end());
	}
	const size_t n = s.pt.size();
	if (n == 0) return;
	const Point *pt = s.pt.data();
	s.link.resize(n);
	s.ringOf.resize(n);
	s.remaining.resize(s.rings.size());
	for (size_t r = 0; r < s.rings.size(); r++) {
		const int32_t b = s.ringStart[r], m = s.rings[r]->size();
		s.remaining[r] = m;
		for (int32_t k = 0; k < m; k++) {
			s.link[b + k] = visFastLink{ k > 0 ? b + k - 1 : -1, k < m - 1 ? b + k + 1 : -1 };
			s.ringOf[b + k] = r;
		}
	}
	visFastLink *link = s.link.data();
	auto resetLinks = [&]() {
		for (size_t r = 0; r < s.rings.size(); r++) {
			const int32_t b = s.ringStart[r], m = s.rings[r]->size();
			s.remaining[r] = m;
			for (int32_t k = 0; k < m; k++) link[b + k] = visFastLink{ k > 0 ? b + k - 1 : -1, k < m - 1 ? b + k + 1 : -1 };
		}
	};

	double minX = pt[0].x(), minY = pt[0].y(), maxX = minX, maxY = minY;
	for (size_t i = 1; i < n; i++) {
		minX = std::min(minX, pt[i].x()); maxX = std::max(maxX, pt[i].x());
		minY = std::min(minY, pt[i].y()); maxY = std::max(maxY, pt[i].y());
	}

	// The grid of the current edges. Edge number g runs from point g to
	// link[g].next (-1: no edge, a ring's last point or a removed one).
	bool useGrid = false; // with few edges, every edge is tested
	int nx = 1, ny = 1;
	double cell = 1;
	auto cellRange = [&](double x0, double y0, double x1, double y1, int &cx0, int &cy0, int &cx1, int &cy1) {
		cx0 = std::max(0, std::min(nx - 1, int((x0 - minX) / cell)));
		cx1 = std::max(0, std::min(nx - 1, int((x1 - minX) / cell)));
		cy0 = std::max(0, std::min(ny - 1, int((y0 - minY) / cell)));
		cy1 = std::max(0, std::min(ny - 1, int((y1 - minY) / cell)));
	};
	// Edge g (from point g to point e) enters / leaves the cells its box covers
	auto insertEdge = [&](int32_t g, int32_t e) {
		const Point &a = pt[g], &b = pt[e];
		const double x0 = std::min(a.x(), b.x()), y0 = std::min(a.y(), b.y());
		const double x1 = std::max(a.x(), b.x()), y1 = std::max(a.y(), b.y());
		const visTopoScratch::CellEntry entry{visFloatDown(x0), visFloatDown(y0), visFloatUp(x1), visFloatUp(y1), g};
		int cx0, cy0, cx1, cy1;
		cellRange(x0, y0, x1, y1, cx0, cy0, cx1, cy1);
		for (int cy = cy0; cy <= cy1; cy++)
			for (int cx = cx0; cx <= cx1; cx++) s.cells[size_t(cy) * nx + cx].push_back(entry);
	};
	auto eraseEdge = [&](int32_t g, int32_t e) {
		const Point &a = pt[g], &b = pt[e];
		int cx0, cy0, cx1, cy1;
		cellRange(std::min(a.x(), b.x()), std::min(a.y(), b.y()), std::max(a.x(), b.x()), std::max(a.y(), b.y()), cx0, cy0, cx1, cy1);
		for (int cy = cy0; cy <= cy1; cy++)
			for (int cx = cx0; cx <= cx1; cx++) {
				auto &v = s.cells[size_t(cy) * nx + cx];
				for (size_t k = 0; k < v.size(); k++)
					if (v[k].g == g) { v[k] = v.back(); v.pop_back(); break; }
			}
	};
	auto buildGrid = [&]() {
		size_t edges = 0;
		for (size_t g = 0; g < n; g++) edges += link[g].next != -1;
		useGrid = edges > 64;
		if (!useGrid) {
			// (edges that are replaced later stay in the list, as -1 edges)
			s.edges.clear();
			for (size_t g = 0; g < n; g++) if (link[g].next != -1) s.edges.push_back(g);
			return;
		}
		const double w = std::max(maxX - minX, 1e-9), hgt = std::max(maxY - minY, 1e-9);
		cell = std::sqrt(w * hgt / double(edges)); // about one edge per cell
		cell = std::max(cell, std::max(w, hgt) / 1024);
		nx = std::min(int(w / cell) + 1, 1024);
		ny = std::min(int(hgt / cell) + 1, 1024);
		if (s.cells.size() < size_t(nx) * ny) s.cells.resize(size_t(nx) * ny);
		for (size_t c = 0; c < size_t(nx) * ny; c++) s.cells[c].clear();
		for (size_t g = 0; g < n; g++) if (link[g].next != -1) insertEdge(g, link[g].next);
	};
	// Calls f(g) for the edges whose boxes may meet the box (x0 y0, x1 y1) (some
	// more than once), until it returns true
	auto anyEdgeNear = [&](double x0, double y0, double x1, double y1, auto &&f) -> bool {
		if (!useGrid) {
			for (int32_t g : s.edges) if (link[g].next != -1 && f(g)) return true;
			return false;
		}
		const float fx0 = visFloatDown(x0), fy0 = visFloatDown(y0), fx1 = visFloatUp(x1), fy1 = visFloatUp(y1);
		int cx0, cy0, cx1, cy1;
		cellRange(x0, y0, x1, y1, cx0, cy0, cx1, cy1);
		for (int cy = cy0; cy <= cy1; cy++)
			for (int cx = cx0; cx <= cx1; cx++)
				for (const auto &e : s.cells[size_t(cy) * nx + cx]) {
					if (e.x1 < fx0 || e.x0 > fx1 || e.y1 < fy0 || e.y0 > fy1) continue;
					if (f(e.g)) return true;
				}
		return false;
	};

	// Removing point b would make an edge cross another one or move a ring across a vertex
	auto blocked = [&](int32_t b) -> bool {
		const int32_t a = link[b].prev, c = link[b].next;
		const Point &A = pt[a], &B = pt[b], &C = pt[c];
		const int orientABC = visSign(visOrient(A, B, C));
		// B on the line A-C: the new edge lies on the two edges it replaces
		if (orientABC == 0) return false;
		const double x0 = std::min({A.x(), B.x(), C.x()}), y0 = std::min({A.y(), B.y(), C.y()});
		const double x1 = std::max({A.x(), B.x(), C.x()}), y1 = std::max({A.y(), B.y(), C.y()});
		return anyEdgeNear(x0, y0, x1, y1, [&](int32_t g) {
			// the two edges that are replaced
			if (g == a || g == b) return false;
			const Point &q1 = pt[g], &q2 = pt[link[g].next];
			if (std::max(q1.x(), q2.x()) < x0 || std::min(q1.x(), q2.x()) > x1 ||
			    std::max(q1.y(), q2.y()) < y0 || std::min(q1.y(), q2.y()) > y1) return false;
			return visBlocks(A, B, C, orientABC, q1, q2);
		});
	};

	// The reduction over the active points; check: only removals that blocked() allows
	s.h.resize(n + 1);
	s.pos.resize(n);
	s.inHeap.assign(n, 0);
	s.active.assign(n, 1);
	visFastHeap heap{s.h.data(), s.pos.data()};
	auto reduce = [&](bool check) {
		heap.size = 0;
		for (size_t i = 0; i < n; i++) {
			s.inHeap[i] = 0;
			if (!s.active[i] || link[i].prev == -1 || link[i].next == -1) continue;
			const double area = doubleTriangleArea(pt[link[i].prev], pt[i], pt[link[i].next]);
			if (area <= threshold) { heap.Push(i, area); s.inHeap[i] = 1; }
		}
		auto setArea = [&](int32_t i, double area) {
			if (!s.active[i] || link[i].prev == -1 || link[i].next == -1) return;
			if (s.inHeap[i]) heap.Update(i, area);
			else if (area <= threshold) { heap.Push(i, area); s.inHeap[i] = 1; }
		};
		while (heap.size > 0) {
			const visFastEntry current = heap.h[0];
			if (current.area > threshold) break;
			heap.Pop();
			const int32_t b = current.item;
			s.inHeap[b] = 0;
			const int32_t r = s.ringOf[b];
			if (s.remaining[r] <= 4) continue;
			if (check && blocked(b)) continue;

			const int32_t a = link[b].prev, c = link[b].next;
			if (s.remaining[r] == 5) {
				// The ring becomes a triangle: it must keep an area
				const int32_t f = s.ringStart[r];
				const int32_t p1 = link[f].next == b ? c : link[f].next;
				const int32_t p2 = link[p1].next == b ? c : link[p1].next;
				if (visOrient(pt[f], pt[p1], pt[p2]) == 0) continue;
			}
			if (check && useGrid) {
				eraseEdge(a, b);
				eraseEdge(b, c);
				insertEdge(a, c);
			}
			link[a].next = c;
			link[c].prev = a;
			link[b] = visFastLink{-1, -1};
			s.remaining[r]--;
			s.checked[a] = check;

			if (link[a].prev != -1) setArea(a, std::max(doubleTriangleArea(pt[link[a].prev], pt[a], pt[c]), current.area));
			if (link[c].next != -1) setArea(c, std::max(doubleTriangleArea(pt[a], pt[c], pt[link[c].next]), current.area));
		}
	};

	// v lies strictly inside the ring of the points a..c (in the array) closed by c-a
	auto strictlyInside = [&](const Point &v, int32_t a, int32_t c) {
		bool in = false;
		for (int32_t k = a; k <= c; k++) {
			const Point &p = pt[k], &q = pt[k == c ? a : k + 1];
			const double o = visOrient(p, q, v);
			if (o == 0 && visOnSegment(p, q, v)) return false;
			if ((p.y() > v.y()) != (q.y() > v.y()) && ((q.y() > p.y()) ? o > 0 : o < 0)) in = !in;
		}
		return in;
	};
	// The edges that make the result differ in topology from the input: an edge
	// a-c of the unchecked simplification that touches another edge (except at
	// a shared end point, without folding back along it), or whose points a..c
	// (the points it replaced and it) enclose a vertex, which so changes sides.
	// Appends them (by their first point) to s.conflicts. Edges that replaced
	// nothing, or that a checked pass made, aren't tested: their conflicts with
	// the others are found from the others, and those among them are the
	// input's own (where it isn't valid itself), which this can't fix.
	auto findConflicts = [&]() {
		s.conflicts.clear();
		for (size_t ai = 0; ai < n; ai++) {
			const int32_t a = ai, c = link[a].next;
			if (c == -1 || c == a + 1 || s.checked[a]) continue;
			const Point &A = pt[a], &C = pt[c];
			bool bad = anyEdgeNear(std::min(A.x(), C.x()), std::min(A.y(), C.y()), std::max(A.x(), C.x()), std::max(A.y(), C.y()),
				[&](int32_t g) { return g != a && visBlocks(A, A, C, 0, pt[g], pt[link[g].next]); });
			if (!bad && c > a + 1) {
				double x0 = A.x(), y0 = A.y(), x1 = x0, y1 = y0;
				for (int32_t k = a + 1; k <= c; k++) {
					x0 = std::min(x0, pt[k].x()); x1 = std::max(x1, pt[k].x());
					y0 = std::min(y0, pt[k].y()); y1 = std::max(y1, pt[k].y());
				}
				bad = anyEdgeNear(x0, y0, x1, y1, [&](int32_t g) {
					const Point &v = pt[g];
					if (g == a || g == c || v.x() < x0 || v.x() > x1 || v.y() < y0 || v.y() > y1) return false;
					return strictlyInside(v, a, c);
				});
			}
			if (bad) s.conflicts.push_back(a);
		}
	};

	// Links ring r as its plain simplification s.plain[r] (a subsequence of the
	// ring, possibly reversed); false if it isn't one
	auto linkPlain = [&](size_t r) -> bool {
		const Ring &q = s.plain[r];
		const int32_t b = s.ringStart[r], m = s.rings[r]->size(), k = q.size();
		if (k >= 2 && k <= m) {
			for (int dir = 0; dir < 2; dir++) {
				// match q (forwards, or backwards) to the ring's points in order: the
				// first to the first, the last to the last, the others in between
				for (int32_t i = b; i < b + m; i++) link[i] = visFastLink{-1, -1};
				int32_t j = b, prev = -1, t = 0;
				for (; t < k; t++) {
					const Point &want = q[dir == 0 ? t : k - 1 - t];
					if (t == k - 1) j = b + m - 1;
					else if (t > 0) while (j < b + m - 1 && !visSame(pt[j], want)) j++;
					if (j <= prev || !visSame(pt[j], want) || (t > 0 && t < k - 1 && j == b + m - 1)) break;
					link[j].prev = prev;
					if (prev != -1) link[prev].next = j;
					prev = j++;
				}
				if (t == k) {
					s.remaining[r] = k;
					return true;
				}
			}
		}
		for (int32_t i = 0; i < m; i++) link[b + i] = visFastLink{ i > 0 ? b + i - 1 : -1, i < m - 1 ? b + i + 1 : -1 };
		s.remaining[r] = m;
		return false;
	};

	// Simplify every ring on its own (or take that from s.plain), then repair
	// locally: the points that the conflicting edges replaced are put back and
	// simplified again, this time checked, with all other points kept. Putting
	// them back can uncover a conflict with a kept edge of the unchecked
	// simplification, so this repeats until there is none; every round turns
	// some of those edges into checked ones.
	s.checked.assign(n, 0);
	bool havePlain = s.plain.size() == s.rings.size();
	for (size_t r = 0; r < s.rings.size() && havePlain; r++) havePlain = linkPlain(r);
	if (!havePlain) {
		resetLinks();
		reduce(false);
	}
	buildGrid();
	for (int round = 0; ; round++) {
		findConflicts();
		bool restored = false;
		std::fill(s.active.begin(), s.active.end(), 0);
		for (int32_t a : s.conflicts) {
			const int32_t c = link[a].next;
			if (c == a + 1) continue;
			restored = true;
			for (int32_t k = a + 1; k < c; k++) { link[k] = visFastLink{k - 1, k + 1}; s.active[k] = 1; }
			link[a].next = a + 1;
			link[c].prev = c - 1;
			s.remaining[s.ringOf[a]] += c - a - 1;
		}
		if (!restored) break;
		if (round == 8) {
			// (rare: then all points are simplified again, checked)
			resetLinks();
			std::fill(s.active.begin(), s.active.end(), 1);
			buildGrid();
			reduce(true);
			break;
		}
		buildGrid();
		reduce(true);
	}

	for (size_t r = 0; r < s.rings.size(); r++) {
		Ring &ring = *s.rings[r];
		if (ring.empty()) continue; // it has no points in the arrays
		ring.clear();
		for (int32_t i = s.ringStart[r]; i != -1; i = link[i].next) ring.push_back(pt[i]);
	}
	s.trim();
}

void simplifyVisTopo(MultiPolygon &mp, double max_distance) {
	visTopoScratch &s = visTopoTls;
	s.rings.clear();
	s.plain.clear();
	for (auto &p : mp) {
		s.rings.push_back(&p.outer());
		for (auto &r : p.inners()) s.rings.push_back(&r);
	}
	visTopoRun(s, max_distance);
}

// The polygons of mp (the result of simplifyVisInPlace on original) fall into
// clusters: polygons whose boxes (in original) overlap, directly or through
// others, are in one cluster. Simplifying only removes points, so polygons of
// different clusters stay apart. A cluster whose simplified polygons are each
// valid and pairwise apart stays as it is; the others are simplified again
// from original with simplifyVisTopo. So the slower simplification only runs
// where rings would cross, which is mostly a few polygons of a multipolygon.
void simplifyVisTopoClusters(MultiPolygon &mp, const MultiPolygon &original, double max_distance) {
	const size_t n = mp.size();
	if (n != original.size()) { mp = original; simplifyVisTopo(mp, max_distance); return; }
	// orientation doesn't matter here (the caller corrects it), but Boost's validity check needs it
	geom::correct(mp);

	auto envelope = [](const Polygon &p) {
		Box b(p.outer().empty() ? Point(0, 0) : p.outer()[0], p.outer().empty() ? Point(0, 0) : p.outer()[0]);
		auto add = [&b](const Ring &r) { for (const Point &q : r) geom::expand(b, q); };
		add(p.outer());
		for (const auto &r : p.inners()) add(r);
		return b;
	};
	std::vector<Box> box(n), simplifiedBox(n);
	for (size_t i = 0; i < n; i++) { box[i] = envelope(original[i]); simplifiedBox[i] = envelope(mp[i]); }
	auto overlap = [](const Box &a, const Box &b) {
		return a.min_corner().x() <= b.max_corner().x() && b.min_corner().x() <= a.max_corner().x() &&
		       a.min_corner().y() <= b.max_corner().y() && b.min_corner().y() <= a.max_corner().y();
	};

	// Union-find over the overlapping boxes (a sweep in x)
	std::vector<uint32_t> parent(n);
	for (size_t i = 0; i < n; i++) parent[i] = i;
	auto find = [&parent](uint32_t i) {
		while (parent[i] != i) { parent[i] = parent[parent[i]]; i = parent[i]; }
		return i;
	};
	std::vector<uint32_t> order(n), active;
	for (size_t i = 0; i < n; i++) order[i] = i;
	std::sort(order.begin(), order.end(), [&box](uint32_t a, uint32_t b) { return box[a].min_corner().x() < box[b].min_corner().x(); });
	for (uint32_t i : order) {
		const double x = box[i].min_corner().x();
		active.erase(std::remove_if(active.begin(), active.end(), [&](uint32_t a) { return box[a].max_corner().x() < x; }), active.end());
		for (uint32_t a : active)
			if (overlap(box[a], box[i])) parent[find(a)] = find(i);
		active.push_back(i);
	}

	// The clusters' polygons, cluster by cluster
	std::vector<uint32_t> members(n);
	for (size_t i = 0; i < n; i++) members[i] = i;
	std::vector<uint32_t> root(n);
	for (size_t i = 0; i < n; i++) root[i] = find(i);
	std::sort(members.begin(), members.end(), [&root](uint32_t a, uint32_t b) { return root[a] < root[b] || (root[a] == root[b] && a < b); });

	visTopoScratch &s = visTopoTls;
	for (size_t b = 0; b < n; ) {
		size_t e = b;
		while (e < n && root[members[e]] == root[members[b]]) e++;
		bool ok = true;
		for (size_t k = b; k < e && ok; k++) {
			const Polygon &p = mp[members[k]];
			ok = polygonDefinitelyValid(p) || geom::is_valid(p);
		}
		for (size_t k = b; k < e && ok; k++)
			for (size_t l = k + 1; l < e && ok; l++) {
				const uint32_t i = members[k], j = members[l];
				if (!overlap(simplifiedBox[i], simplifiedBox[j])) continue;
				ok = polygonsDefinitelyApart(mp[i], mp[j]) || !geom::intersects(mp[i], mp[j]);
			}
		if (!ok) {
			// the cluster's polygons from original, with their plain simplification
			s.rings.clear();
			s.plain.clear();
			for (size_t k = b; k < e; k++) {
				Polygon &p = mp[members[k]];
				s.plain.push_back(std::move(p.outer()));
				for (auto &r : p.inners()) s.plain.push_back(std::move(r));
				p = original[members[k]];
				s.rings.push_back(&p.outer());
				for (auto &r : p.inners()) s.rings.push_back(&r);
			}
			visTopoRun(s, max_distance);
		}
		b = e;
	}
}

// Is mp valid as a whole, whichever way its rings are oriented? (Rings in tile
// coordinates are reversed, because y points down there.)
static bool validInAnyOrientation(const MultiPolygon &mp) {
	if (multiPolygonDefinitelyValidOrReversed(mp) != 0) return true;
	MultiPolygon corrected = mp;
	geom::correct(corrected);
	RingPointIndexScope pointIndex;
	return geom::is_valid(corrected);
}

// The same as mp = simplifyVis(mp, max_distance, allValid), without new rings
void simplifyVisInPlace(MultiPolygon &mp, double max_distance, bool &allValid) {
	const double threshold = max_distance * max_distance * 4;
	const size_t retain = 4;
	static thread_local MultiPolygon original;
	original = mp;
	for (auto &p : mp) {
		visvalingamInPlace(p.outer(), threshold, retain);
		for (auto &ring : p.inners()) visvalingamInPlace(ring, threshold, retain);
	}
	// Per-ring simplification can leave rings that cross each other, also rings of
	// different polygons, which the repair below can't see: it goes polygon by
	// polygon. Few geometries need it, so only those are repaired where the rings
	// cross: the points there are simplified again with the check that keeps the
	// rings apart, all others stay. Crossings that were there before already
	// (rounding to tile coordinates makes some) are left to the repair below.
	if (!validInAnyOrientation(mp)) simplifyVisTopoClusters(mp, original, max_distance);
	// For the rest, use the area-preserving repair instead of a bare make_valid: on
	// large/complex geometries an unconditional dissolve can collapse the polygon
	// and drop almost all of its area (which showed up as missing lake tiles at low
	// zoom). repair_multi_polygon keeps the simplified geometry untouched if a
	// repair would not preserve the covered area.
	allValid = repair_multi_polygon(mp);
}
