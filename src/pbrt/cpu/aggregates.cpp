// pbrt is Copyright(c) 1998-2020 Matt Pharr, Wenzel Jakob, and Greg Humphreys.
// The pbrt source code is licensed under the Apache License, Version 2.0.
// SPDX: Apache-2.0

#include <pbrt/cpu/aggregates.h>

#include <pbrt/interaction.h>
#include <pbrt/options.h>
#include <pbrt/paramdict.h>
#include <pbrt/shapes.h>
#include <pbrt/util/error.h>
#include <pbrt/util/log.h>
#include <pbrt/util/math.h>
#include <pbrt/util/memory.h>
#include <pbrt/util/parallel.h>
#include <pbrt/util/print.h>
#include <pbrt/util/stats.h>

#include <algorithm>
#include <queue>
#include <tuple>

namespace pbrt {

STAT_MEMORY_COUNTER("Memory/BVH", treeBytes);
STAT_RATIO("BVH/Primitives per leaf node", totalPrimitives, totalLeafNodes);
STAT_COUNTER("BVH/Interior nodes", interiorNodes);
STAT_COUNTER("BVH/Leaf nodes", leafNodes);
STAT_PIXEL_COUNTER("BVH/Nodes visited", bvhNodesVisited);

// MortonPrimitive Definition
struct MortonPrimitive {
    int primitiveIndex;
    uint32_t mortonCode;
};

// LBVHTreelet Definition
struct LBVHTreelet {
    size_t startIndex, nPrimitives;
    BVHBuildNode *buildNodes;
};

// BVHAggregate Utility Functions
static void RadixSort(std::vector<MortonPrimitive> *v) {
    std::vector<MortonPrimitive> tempVector(v->size());
    constexpr int bitsPerPass = 6;
    constexpr int nBits = 30;
    static_assert((nBits % bitsPerPass) == 0,
                  "Radix sort bitsPerPass must evenly divide nBits");
    constexpr int nPasses = nBits / bitsPerPass;
    for (int pass = 0; pass < nPasses; ++pass) {
        // Perform one pass of radix sort, sorting _bitsPerPass_ bits
        int lowBit = pass * bitsPerPass;
        // Set in and out vector references for radix sort pass
        std::vector<MortonPrimitive> &in = (pass & 1) ? tempVector : *v;
        std::vector<MortonPrimitive> &out = (pass & 1) ? *v : tempVector;

        // Count number of zero bits in array for current radix sort bit
        constexpr int nBuckets = 1 << bitsPerPass;
        int bucketCount[nBuckets] = {0};
        constexpr int bitMask = (1 << bitsPerPass) - 1;
        for (const MortonPrimitive &mp : in) {
            int bucket = (mp.mortonCode >> lowBit) & bitMask;
            CHECK_GE(bucket, 0);
            CHECK_LT(bucket, nBuckets);
            ++bucketCount[bucket];
        }

        // Compute starting index in output array for each bucket
        int outIndex[nBuckets];
        outIndex[0] = 0;
        for (int i = 1; i < nBuckets; ++i)
            outIndex[i] = outIndex[i - 1] + bucketCount[i - 1];

        // Store sorted values in output array
        for (const MortonPrimitive &mp : in) {
            int bucket = (mp.mortonCode >> lowBit) & bitMask;
            out[outIndex[bucket]++] = mp;
        }
    }
    // Copy final result from _tempVector_, if needed
    if (nPasses & 1)
        std::swap(*v, tempVector);
}

// BVHSplitBucket Definition
struct BVHSplitBucket {
    int count = 0;
    Bounds3f bounds;
};

// BVHPrimitive Definition
struct BVHPrimitive {
    BVHPrimitive() {}
    BVHPrimitive(size_t primitiveIndex, const Bounds3f &bounds)
        : primitiveIndex(primitiveIndex), bounds(bounds) {}
    size_t primitiveIndex;
    Bounds3f bounds;
    // BVHPrimitive Public Methods
    Point3f Centroid() const { return .5f * bounds.pMin + .5f * bounds.pMax; }
};

// BVHBuildNode Definition
struct BVHBuildNode {
    // BVHBuildNode Public Methods
    void InitLeaf(int first, int n, const Bounds3f &b) {
        firstPrimOffset = first;
        nPrimitives = n;
        bounds = b;
        children[0] = children[1] = nullptr;
        ++leafNodes;
        ++totalLeafNodes;
        totalPrimitives += n;
    }

    void InitInterior(int axis, BVHBuildNode *c0, BVHBuildNode *c1) {
        children[0] = c0;
        children[1] = c1;
        bounds = Union(c0->bounds, c1->bounds);
        splitAxis = axis;
        nPrimitives = 0;
        ++interiorNodes;
    }

    Bounds3f bounds;
    BVHBuildNode *children[2];
    int splitAxis, firstPrimOffset, nPrimitives;
};

// LinearBVHNode Definition
struct alignas(32) LinearBVHNode {
    Bounds3f bounds;
    union {
        int primitivesOffset;   // leaf
        int firstChildOffset;   // interior
    };
    uint16_t nPrimitives;  // 0 -> interior node
    // Interior node children form two groups of 1 or 2 nodes; _axis_ orders the groups,
    // group axes order the children within a group
    uint8_t axis : 2;
    uint8_t firstGroupAxis : 2;
    uint8_t secondGroupAxis : 2;
    uint8_t firstGroupSize : 2;
    uint8_t secondGroupSize : 2;
};

static void push_child_group(int groupOffset, int groupSize, int groupAxis,
                             const int dirIsNeg[3], int *nodesToVisit, int *toVisitOffset) {
    if (groupSize == 1) {
        nodesToVisit[(*toVisitOffset)++] = groupOffset;
        return;
    }
    int nearChild = dirIsNeg[groupAxis] ? groupOffset + 1 : groupOffset;
    int farChild = dirIsNeg[groupAxis] ? groupOffset : groupOffset + 1;
    nodesToVisit[(*toVisitOffset)++] = farChild;
    nodesToVisit[(*toVisitOffset)++] = nearChild;
}

static int push_children_and_pop_nearest(const LinearBVHNode &node, const int dirIsNeg[3],
                                         int *nodesToVisit, int *toVisitOffset) {
    int firstGroupOffset = node.firstChildOffset;
    int secondGroupOffset = node.firstChildOffset + node.firstGroupSize;
    if (dirIsNeg[node.axis]) {
        push_child_group(firstGroupOffset, node.firstGroupSize, node.firstGroupAxis, dirIsNeg,
                         nodesToVisit, toVisitOffset);
        push_child_group(secondGroupOffset, node.secondGroupSize, node.secondGroupAxis,
                         dirIsNeg, nodesToVisit, toVisitOffset);
    } else {
        push_child_group(secondGroupOffset, node.secondGroupSize, node.secondGroupAxis,
                         dirIsNeg, nodesToVisit, toVisitOffset);
        push_child_group(firstGroupOffset, node.firstGroupSize, node.firstGroupAxis, dirIsNeg,
                         nodesToVisit, toVisitOffset);
    }
    return nodesToVisit[--*toVisitOffset];
}

// BVHAggregate Method Definitions
BVHAggregate::BVHAggregate(std::vector<Primitive> prims, int maxPrimsInNode,
                           SplitMethod splitMethod, bool fourWide)
    : maxPrimsInNode(std::min(255, maxPrimsInNode)),
      primitives(std::move(prims)),
      splitMethod(splitMethod),
      fourWide(fourWide) {
    CHECK(!primitives.empty());
    // Build BVH from _primitives_
    // Initialize _bvhPrimitives_ array for primitives
    std::vector<BVHPrimitive> bvhPrimitives(primitives.size());
    for (size_t i = 0; i < primitives.size(); ++i)
        bvhPrimitives[i] = BVHPrimitive(i, primitives[i].Bounds());

    // Build BVH for primitives using _bvhPrimitives_
    // Declare _Allocator_s used for BVH construction
    pstd::pmr::monotonic_buffer_resource resource;
    Allocator alloc(&resource);
    using Resource = pstd::pmr::monotonic_buffer_resource;
    std::vector<std::unique_ptr<Resource>> threadBufferResources;
    ThreadLocal<Allocator> threadAllocators([&threadBufferResources]() {
        threadBufferResources.push_back(std::make_unique<Resource>());
        auto ptr = threadBufferResources.back().get();
        return Allocator(ptr);
    });

    std::vector<Primitive> orderedPrims(primitives.size());
    BVHBuildNode *root;
    // Build BVH according to selected _splitMethod_
    std::atomic<int> totalNodes{0};
    if (splitMethod == SplitMethod::HLBVH) {
        root = buildHLBVH(alloc, bvhPrimitives, &totalNodes, orderedPrims);
    } else {
        std::atomic<int> orderedPrimsOffset{0};
        root = buildRecursive(threadAllocators, pstd::span<BVHPrimitive>(bvhPrimitives),
                              &totalNodes, &orderedPrimsOffset, orderedPrims);
        CHECK_EQ(orderedPrimsOffset.load(), orderedPrims.size());
    }
    primitives.swap(orderedPrims);

    // Convert BVH into compact representation in _nodes_ array
    bvhPrimitives.resize(0);
    bvhPrimitives.shrink_to_fit();
    nodes = new LinearBVHNode[totalNodes];
    int offset = 0;
    flattenBVH(root, &offset);
    if (fourWide)
        CHECK_LE(offset, totalNodes.load());
    else
        CHECK_EQ(offset, totalNodes.load());
    LOG_VERBOSE("BVH created with %d nodes for %d primitives (%.2f MB)", offset,
                (int)primitives.size(),
                float(offset * sizeof(LinearBVHNode)) / (1024.f * 1024.f));
    treeBytes += offset * sizeof(LinearBVHNode) + sizeof(*this) +
                 primitives.size() * sizeof(primitives[0]);
}

BVHBuildNode *BVHAggregate::buildRecursive(ThreadLocal<Allocator> &threadAllocators,
                                           pstd::span<BVHPrimitive> bvhPrimitives,
                                           std::atomic<int> *totalNodes,
                                           std::atomic<int> *orderedPrimsOffset,
                                           std::vector<Primitive> &orderedPrims) {
    DCHECK_NE(bvhPrimitives.size(), 0);
    Allocator alloc = threadAllocators.Get();
    BVHBuildNode *node = alloc.new_object<BVHBuildNode>();
    // Initialize _BVHBuildNode_ for primitive range
    ++*totalNodes;
    // Compute bounds of all primitives in BVH node
    Bounds3f bounds;
    for (const auto &prim : bvhPrimitives)
        bounds = Union(bounds, prim.bounds);

    if (bounds.SurfaceArea() == 0 || bvhPrimitives.size() == 1) {
        // Create leaf _BVHBuildNode_
        int firstPrimOffset = orderedPrimsOffset->fetch_add(bvhPrimitives.size());
        for (size_t i = 0; i < bvhPrimitives.size(); ++i) {
            int index = bvhPrimitives[i].primitiveIndex;
            orderedPrims[firstPrimOffset + i] = primitives[index];
        }
        node->InitLeaf(firstPrimOffset, bvhPrimitives.size(), bounds);
        return node;

    } else {
        // Compute bound of primitive centroids and choose split dimension _dim_
        Bounds3f centroidBounds;
        for (const auto &prim : bvhPrimitives)
            centroidBounds = Union(centroidBounds, prim.Centroid());
        int dim = centroidBounds.MaxDimension();

        // Partition primitives into two sets and build children
        if (centroidBounds.pMax[dim] == centroidBounds.pMin[dim]) {
            // Create leaf _BVHBuildNode_
            int firstPrimOffset = orderedPrimsOffset->fetch_add(bvhPrimitives.size());
            for (size_t i = 0; i < bvhPrimitives.size(); ++i) {
                int index = bvhPrimitives[i].primitiveIndex;
                orderedPrims[firstPrimOffset + i] = primitives[index];
            }
            node->InitLeaf(firstPrimOffset, bvhPrimitives.size(), bounds);
            return node;

        } else {
            int mid = bvhPrimitives.size() / 2;
            // Partition primitives based on _splitMethod_
            switch (splitMethod) {
            case SplitMethod::Middle: {
                // Partition primitives through node's midpoint
                Float pmid = (centroidBounds.pMin[dim] + centroidBounds.pMax[dim]) / 2;
                auto midIter = std::partition(bvhPrimitives.begin(), bvhPrimitives.end(),
                                              [dim, pmid](const BVHPrimitive &pi) {
                                                  return pi.Centroid()[dim] < pmid;
                                              });
                mid = midIter - bvhPrimitives.begin();
                // For lots of prims with large overlapping bounding boxes, this
                // may fail to partition; in that case do not break and fall through
                // to EqualCounts.
                if (midIter != bvhPrimitives.begin() && midIter != bvhPrimitives.end())
                    break;
            }
            case SplitMethod::EqualCounts: {
                // Partition primitives into equally sized subsets
                mid = bvhPrimitives.size() / 2;
                std::nth_element(bvhPrimitives.begin(), bvhPrimitives.begin() + mid,
                                 bvhPrimitives.end(),
                                 [dim](const BVHPrimitive &a, const BVHPrimitive &b) {
                                     return a.Centroid()[dim] < b.Centroid()[dim];
                                 });

                break;
            }
            case SplitMethod::SAH:
            case SplitMethod::SAH3:
            default: {
                // Partition primitives using approximate SAH
                if (bvhPrimitives.size() <= 2) {
                    // Partition primitives into equally sized subsets
                    mid = bvhPrimitives.size() / 2;
                    std::nth_element(bvhPrimitives.begin(), bvhPrimitives.begin() + mid,
                                     bvhPrimitives.end(),
                                     [dim](const BVHPrimitive &a, const BVHPrimitive &b) {
                                         return a.Centroid()[dim] < b.Centroid()[dim];
                                     });

                                } else {
                    constexpr int nBuckets = 12;
                    constexpr int nSplits = nBuckets - 1;

                    // "sah" tests only the widest axis; "sah3" tests x, y and z
                    bool allAxes = (splitMethod == SplitMethod::SAH3);
                    int dimBegin = allAxes ? 0 : dim;
                    int dimEnd = allAxes ? 3 : dim + 1;

                    // Find bucket to split at that minimizes SAH metric
                    int bestDim = dim;
                    int minCostSplitBucket = -1;
                    Float minCost = Infinity;

                    for (int d = dimBegin; d < dimEnd; ++d) {
                        // Skip axes where all centroids coincide (nothing to split)
                        if (centroidBounds.pMax[d] == centroidBounds.pMin[d])
                            continue;

                        // Bin primitives along axis d
                        BVHSplitBucket buckets[nBuckets];
                        for (const auto &prim : bvhPrimitives) {
                            int b = nBuckets * centroidBounds.Offset(prim.Centroid())[d];
                            if (b == nBuckets)
                                b = nBuckets - 1;
                            buckets[b].count++;
                            buckets[b].bounds = Union(buckets[b].bounds, prim.bounds);
                        }

                        // Forward and backward scans, same as the original code
                        Float costs[nSplits] = {};
                        int countBelow = 0;
                        Bounds3f boundBelow;
                        for (int i = 0; i < nSplits; ++i) {
                            boundBelow = Union(boundBelow, buckets[i].bounds);
                            countBelow += buckets[i].count;
                            costs[i] += countBelow * boundBelow.SurfaceArea();
                        }
                        int countAbove = 0;
                        Bounds3f boundAbove;
                        for (int i = nSplits; i >= 1; --i) {
                            boundAbove = Union(boundAbove, buckets[i].bounds);
                            countAbove += buckets[i].count;
                            costs[i - 1] += countAbove * boundAbove.SurfaceArea();
                        }

                        // Keep the cheapest split over all tested axes
                        for (int i = 0; i < nSplits; ++i) {
                            if (costs[i] < minCost) {
                                minCost = costs[i];
                                minCostSplitBucket = i;
                                bestDim = d;
                            }
                        }
                    }

                    // The node's split axis is also used later by traversal
                    // (InitInterior), so it must be the axis actually chosen
                    dim = bestDim;

                    Float leafCost = bvhPrimitives.size();
                    minCost = 1.f / 2.f + minCost / bounds.SurfaceArea();

                    // Either create leaf or split primitives at selected SAH bucket
                    if (bvhPrimitives.size() > maxPrimsInNode || minCost < leafCost) {
                        auto midIter = std::partition(
                            bvhPrimitives.begin(), bvhPrimitives.end(),
                            [=](const BVHPrimitive &bp) {
                                int b =
                                    nBuckets * centroidBounds.Offset(bp.Centroid())[dim];
                                if (b == nBuckets)
                                    b = nBuckets - 1;
                                return b <= minCostSplitBucket;
                            });
                        mid = midIter - bvhPrimitives.begin();
                    } else {
                        // Create leaf _BVHBuildNode_
                        int firstPrimOffset =
                            orderedPrimsOffset->fetch_add(bvhPrimitives.size());
                        for (size_t i = 0; i < bvhPrimitives.size(); ++i) {
                            int index = bvhPrimitives[i].primitiveIndex;
                            orderedPrims[firstPrimOffset + i] = primitives[index];
                        }
                        node->InitLeaf(firstPrimOffset, bvhPrimitives.size(), bounds);
                        return node;
                    }
                }

                break;
            }
            }

            BVHBuildNode *children[2];
            // Recursively build BVHs for _children_
            if (bvhPrimitives.size() > 128 * 1024) {
                // Recursively build child BVHs in parallel
                ParallelFor(0, 2, [&](int i) {
                    if (i == 0)
                        children[0] = buildRecursive(
                            threadAllocators, bvhPrimitives.subspan(0, mid), totalNodes,
                            orderedPrimsOffset, orderedPrims);
                    else
                        children[1] =
                            buildRecursive(threadAllocators, bvhPrimitives.subspan(mid),
                                           totalNodes, orderedPrimsOffset, orderedPrims);
                });

            } else {
                // Recursively build child BVHs sequentially
                children[0] =
                    buildRecursive(threadAllocators, bvhPrimitives.subspan(0, mid),
                                   totalNodes, orderedPrimsOffset, orderedPrims);
                children[1] =
                    buildRecursive(threadAllocators, bvhPrimitives.subspan(mid),
                                   totalNodes, orderedPrimsOffset, orderedPrims);
            }

            node->InitInterior(dim, children[0], children[1]);
        }
    }

    return node;
}

BVHBuildNode *BVHAggregate::buildHLBVH(Allocator alloc,
                                       const std::vector<BVHPrimitive> &bvhPrimitives,
                                       std::atomic<int> *totalNodes,
                                       std::vector<Primitive> &orderedPrims) {
    // Compute bounding box of all primitive centroids
    Bounds3f bounds;
    for (const BVHPrimitive &prim : bvhPrimitives)
        bounds = Union(bounds, prim.Centroid());

    // Compute Morton indices of primitives
    std::vector<MortonPrimitive> mortonPrims(bvhPrimitives.size());
    ParallelFor(0, bvhPrimitives.size(), [&](int64_t i) {
        // Initialize _mortonPrims[i]_ for _i_th primitive
        constexpr int mortonBits = 10;
        constexpr int mortonScale = 1 << mortonBits;
        mortonPrims[i].primitiveIndex = bvhPrimitives[i].primitiveIndex;
        Vector3f centroidOffset = bounds.Offset(bvhPrimitives[i].Centroid());
        Vector3f offset = centroidOffset * mortonScale;
        mortonPrims[i].mortonCode = EncodeMorton3(offset.x, offset.y, offset.z);
    });

    // Radix sort primitive Morton indices
    RadixSort(&mortonPrims);

    // Create LBVH treelets at bottom of BVH
    // Find intervals of primitives for each treelet
    std::vector<LBVHTreelet> treeletsToBuild;
    for (size_t start = 0, end = 1; end <= mortonPrims.size(); ++end) {
        uint32_t mask = 0b00111111111111000000000000000000;
        if (end == (int)mortonPrims.size() || ((mortonPrims[start].mortonCode & mask) !=
                                               (mortonPrims[end].mortonCode & mask))) {
            // Add entry to _treeletsToBuild_ for this treelet
            size_t nPrimitives = end - start;
            int maxBVHNodes = 2 * nPrimitives - 1;
            BVHBuildNode *nodes = alloc.allocate_object<BVHBuildNode>(maxBVHNodes);
            treeletsToBuild.push_back({start, nPrimitives, nodes});

            start = end;
        }
    }

    // Create LBVHs for treelets in parallel
    std::atomic<int> orderedPrimsOffset(0);
    ParallelFor(0, treeletsToBuild.size(), [&](int i) {
        // Generate _i_th LBVH treelet
        int nodesCreated = 0;
        const int firstBitIndex = 29 - 12;
        LBVHTreelet &tr = treeletsToBuild[i];
        tr.buildNodes = emitLBVH(
            tr.buildNodes, bvhPrimitives, &mortonPrims[tr.startIndex], tr.nPrimitives,
            &nodesCreated, orderedPrims, &orderedPrimsOffset, firstBitIndex);
        *totalNodes += nodesCreated;
    });

    // Create and return SAH BVH from LBVH treelets
    std::vector<BVHBuildNode *> finishedTreelets;
    finishedTreelets.reserve(treeletsToBuild.size());
    for (LBVHTreelet &treelet : treeletsToBuild)
        finishedTreelets.push_back(treelet.buildNodes);
    return buildUpperSAH(alloc, finishedTreelets, 0, finishedTreelets.size(), totalNodes);
}

BVHBuildNode *BVHAggregate::emitLBVH(BVHBuildNode *&buildNodes,
                                     const std::vector<BVHPrimitive> &bvhPrimitives,
                                     MortonPrimitive *mortonPrims, int nPrimitives,
                                     int *totalNodes,
                                     std::vector<Primitive> &orderedPrims,
                                     std::atomic<int> *orderedPrimsOffset, int bitIndex) {
    CHECK_GT(nPrimitives, 0);
    if (bitIndex == -1 || nPrimitives < maxPrimsInNode) {
        // Create and return leaf node of LBVH treelet
        ++*totalNodes;
        BVHBuildNode *node = buildNodes++;
        Bounds3f bounds;
        int firstPrimOffset = orderedPrimsOffset->fetch_add(nPrimitives);
        for (int i = 0; i < nPrimitives; ++i) {
            int primitiveIndex = mortonPrims[i].primitiveIndex;
            orderedPrims[firstPrimOffset + i] = primitives[primitiveIndex];
            bounds = Union(bounds, bvhPrimitives[primitiveIndex].bounds);
        }
        node->InitLeaf(firstPrimOffset, nPrimitives, bounds);
        return node;

    } else {
        int mask = 1 << bitIndex;
        // Advance to next subtree level if there is no LBVH split for this bit
        if ((mortonPrims[0].mortonCode & mask) ==
            (mortonPrims[nPrimitives - 1].mortonCode & mask))
            return emitLBVH(buildNodes, bvhPrimitives, mortonPrims, nPrimitives,
                            totalNodes, orderedPrims, orderedPrimsOffset, bitIndex - 1);

        // Find LBVH split point for this dimension
        int splitOffset = FindInterval(nPrimitives, [&](int index) {
            return ((mortonPrims[0].mortonCode & mask) ==
                    (mortonPrims[index].mortonCode & mask));
        });
        ++splitOffset;
        CHECK_LE(splitOffset, nPrimitives - 1);
        CHECK_NE(mortonPrims[splitOffset - 1].mortonCode & mask,
                 mortonPrims[splitOffset].mortonCode & mask);

        // Create and return interior LBVH node
        (*totalNodes)++;
        BVHBuildNode *node = buildNodes++;
        BVHBuildNode *lbvh[2] = {
            emitLBVH(buildNodes, bvhPrimitives, mortonPrims, splitOffset, totalNodes,
                     orderedPrims, orderedPrimsOffset, bitIndex - 1),
            emitLBVH(buildNodes, bvhPrimitives, &mortonPrims[splitOffset],
                     nPrimitives - splitOffset, totalNodes, orderedPrims,
                     orderedPrimsOffset, bitIndex - 1)};
        int axis = bitIndex % 3;
        node->InitInterior(axis, lbvh[0], lbvh[1]);
        return node;
    }
}

void BVHAggregate::flattenBVH(BVHBuildNode *root, int *offset) {
    struct PendingNode {
        BVHBuildNode *buildNode = nullptr;
        int linearIndex = 0;
    };
    struct ChildGroup {
        BVHBuildNode *nodes[2] = {};
        int size = 0;
        int axis = 0;
    };
    auto makeGroup = [this](BVHBuildNode *child) -> ChildGroup {
        if (fourWide && child->nPrimitives == 0)
            return {{child->children[0], child->children[1]}, 2, child->splitAxis};
        return {{child, nullptr}, 1, 0};
    };

    std::queue<PendingNode> queue;
    queue.push({root, (*offset)++});
    while (!queue.empty()) {
        PendingNode pending = queue.front();
        queue.pop();
        BVHBuildNode *node = pending.buildNode;
        LinearBVHNode *linearNode = &nodes[pending.linearIndex];
        linearNode->bounds = node->bounds;
        if (node->nPrimitives > 0) {
            CHECK(!node->children[0] && !node->children[1]);
            CHECK_LT(node->nPrimitives, 65536);
            linearNode->primitivesOffset = node->firstPrimOffset;
            linearNode->nPrimitives = node->nPrimitives;
        } else {
            ChildGroup firstGroup = makeGroup(node->children[0]);
            ChildGroup secondGroup = makeGroup(node->children[1]);
            linearNode->axis = node->splitAxis;
            linearNode->firstGroupAxis = firstGroup.axis;
            linearNode->secondGroupAxis = secondGroup.axis;
            linearNode->firstGroupSize = firstGroup.size;
            linearNode->secondGroupSize = secondGroup.size;
            linearNode->nPrimitives = 0;
            linearNode->firstChildOffset = *offset;
            for (const ChildGroup &group : {firstGroup, secondGroup})
                for (int childIndex = 0; childIndex < group.size; ++childIndex)
                    queue.push({group.nodes[childIndex], (*offset)++});
        }
    }
}

Bounds3f BVHAggregate::Bounds() const {
    CHECK(nodes);
    return nodes[0].bounds;
}

pstd::optional<ShapeIntersection> BVHAggregate::Intersect(const Ray &ray,
                                                          Float tMax) const {
    if (!nodes)
        return {};
    pstd::optional<ShapeIntersection> si;
    Vector3f invDir(1 / ray.d.x, 1 / ray.d.y, 1 / ray.d.z);
    int dirIsNeg[3] = {int(invDir.x < 0), int(invDir.y < 0), int(invDir.z < 0)};
    // Follow ray through BVH nodes to find primitive intersections
    int toVisitOffset = 0, currentNodeIndex = 0;
    int nodesToVisit[128];
    int nodesVisited = 0;
    while (true) {
        ++nodesVisited;
        const LinearBVHNode *node = &nodes[currentNodeIndex];
        // Check ray against BVH node
        if (node->bounds.IntersectP(ray.o, ray.d, tMax, invDir, dirIsNeg)) {
            if (node->nPrimitives > 0) {
                // Intersect ray with primitives in leaf BVH node
                for (int i = 0; i < node->nPrimitives; ++i) {
                    // Check for intersection with primitive in BVH node
                    pstd::optional<ShapeIntersection> primSi =
                        primitives[node->primitivesOffset + i].Intersect(ray, tMax);
                    if (primSi) {
                        si = primSi;
                        tMax = si->tHit;
                    }
                }
                if (toVisitOffset == 0)
                    break;
                currentNodeIndex = nodesToVisit[--toVisitOffset];

            } else {
                ++interiorNodesExpanded;
                currentNodeIndex = push_children_and_pop_nearest(*node, dirIsNeg, nodesToVisit,
                                                                 &toVisitOffset);
            }
        } else {
            if (toVisitOffset == 0)
                break;
            currentNodeIndex = nodesToVisit[--toVisitOffset];
        }
    }

    bvhNodesVisited += nodesVisited;
    traversalNodesVisited += nodesVisited;
    return si;
}

bool BVHAggregate::IntersectP(const Ray &ray, Float tMax) const {
    if (!nodes)
        return false;
    Vector3f invDir(1.f / ray.d.x, 1.f / ray.d.y, 1.f / ray.d.z);
    int dirIsNeg[3] = {static_cast<int>(invDir.x < 0), static_cast<int>(invDir.y < 0),
                       static_cast<int>(invDir.z < 0)};
    int nodesToVisit[128];
    int toVisitOffset = 0, currentNodeIndex = 0;
    int nodesVisited = 0;

    while (true) {
        ++nodesVisited;
        const LinearBVHNode *node = &nodes[currentNodeIndex];
        if (node->bounds.IntersectP(ray.o, ray.d, tMax, invDir, dirIsNeg)) {
            // Process BVH node _node_ for traversal
            if (node->nPrimitives > 0) {
                for (int i = 0; i < node->nPrimitives; ++i) {
                    if (primitives[node->primitivesOffset + i].IntersectP(ray, tMax)) {
                        bvhNodesVisited += nodesVisited;
                        traversalNodesVisited += nodesVisited;
                        return true;
                    }
                }
                if (toVisitOffset == 0)
                    break;
                currentNodeIndex = nodesToVisit[--toVisitOffset];
            } else {
                ++interiorNodesExpanded;
                currentNodeIndex = push_children_and_pop_nearest(*node, dirIsNeg, nodesToVisit,
                                                                 &toVisitOffset);
            }
        } else {
            if (toVisitOffset == 0)
                break;
            currentNodeIndex = nodesToVisit[--toVisitOffset];
        }
    }
    bvhNodesVisited += nodesVisited;
    traversalNodesVisited += nodesVisited;
    return false;
}

BVHBuildNode *BVHAggregate::buildUpperSAH(Allocator alloc,
                                          std::vector<BVHBuildNode *> &treeletRoots,
                                          int start, int end,
                                          std::atomic<int> *totalNodes) const {
    CHECK_LT(start, end);
    int nNodes = end - start;
    if (nNodes == 1)
        return treeletRoots[start];
    (*totalNodes)++;
    BVHBuildNode *node = alloc.new_object<BVHBuildNode>();

    // Compute bounds of all nodes under this HLBVH node
    Bounds3f bounds;
    for (int i = start; i < end; ++i)
        bounds = Union(bounds, treeletRoots[i]->bounds);

    // Compute bound of HLBVH node centroids, choose split dimension _dim_
    Bounds3f centroidBounds;
    for (int i = start; i < end; ++i) {
        Point3f centroid =
            (treeletRoots[i]->bounds.pMin + treeletRoots[i]->bounds.pMax) * 0.5f;
        centroidBounds = Union(centroidBounds, centroid);
    }
    int dim = centroidBounds.MaxDimension();
    // FIXME: if this hits, what do we need to do?
    // Make sure the SAH split below does something... ?
    CHECK_NE(centroidBounds.pMax[dim], centroidBounds.pMin[dim]);

    // Allocate _BVHSplitBucket_ for SAH partition buckets
    constexpr int nBuckets = 12;
    struct BVHSplitBucket {
        int count = 0;
        Bounds3f bounds;
    };
    BVHSplitBucket buckets[nBuckets];

    // Initialize _BVHSplitBucket_ for HLBVH SAH partition buckets
    for (int i = start; i < end; ++i) {
        Float centroid =
            (treeletRoots[i]->bounds.pMin[dim] + treeletRoots[i]->bounds.pMax[dim]) *
            0.5f;
        int b = nBuckets * ((centroid - centroidBounds.pMin[dim]) /
                            (centroidBounds.pMax[dim] - centroidBounds.pMin[dim]));
        if (b == nBuckets)
            b = nBuckets - 1;
        CHECK_GE(b, 0);
        CHECK_LT(b, nBuckets);
        buckets[b].count++;
        buckets[b].bounds = Union(buckets[b].bounds, treeletRoots[i]->bounds);
    }

    // Compute costs for splitting after each bucket
    Float cost[nBuckets - 1];
    for (int i = 0; i < nBuckets - 1; ++i) {
        Bounds3f b0, b1;
        int count0 = 0, count1 = 0;
        for (int j = 0; j <= i; ++j) {
            b0 = Union(b0, buckets[j].bounds);
            count0 += buckets[j].count;
        }
        for (int j = i + 1; j < nBuckets; ++j) {
            b1 = Union(b1, buckets[j].bounds);
            count1 += buckets[j].count;
        }
        cost[i] = .125f + (count0 * b0.SurfaceArea() + count1 * b1.SurfaceArea()) /
                              bounds.SurfaceArea();
    }

    // Find bucket to split at that minimizes SAH metric
    Float minCost = cost[0];
    int minCostSplitBucket = 0;
    for (int i = 1; i < nBuckets - 1; ++i) {
        if (cost[i] < minCost) {
            minCost = cost[i];
            minCostSplitBucket = i;
        }
    }

    // Split nodes and create interior HLBVH SAH node
    BVHBuildNode **pmid = std::partition(
        &treeletRoots[start], &treeletRoots[end - 1] + 1, [=](const BVHBuildNode *node) {
            Float centroid = (node->bounds.pMin[dim] + node->bounds.pMax[dim]) * 0.5f;
            int b = nBuckets * ((centroid - centroidBounds.pMin[dim]) /
                                (centroidBounds.pMax[dim] - centroidBounds.pMin[dim]));
            if (b == nBuckets)
                b = nBuckets - 1;
            CHECK_GE(b, 0);
            CHECK_LT(b, nBuckets);
            return b <= minCostSplitBucket;
        });
    int mid = pmid - &treeletRoots[0];
    CHECK_GT(mid, start);
    CHECK_LT(mid, end);
    node->InitInterior(dim,
                       this->buildUpperSAH(alloc, treeletRoots, start, mid, totalNodes),
                       this->buildUpperSAH(alloc, treeletRoots, mid, end, totalNodes));
    return node;
}

BVHAggregate *BVHAggregate::Create(std::vector<Primitive> prims,
                                   const ParameterDictionary &parameters) {
    std::string splitMethodName = Options->bvhSplitMethod.empty()
                                      ? parameters.GetOneString("splitmethod", "sah")
                                      : Options->bvhSplitMethod;
    BVHAggregate::SplitMethod splitMethod;
    if (splitMethodName == "sah")
        splitMethod = BVHAggregate::SplitMethod::SAH;
    else if (splitMethodName == "sah3")
        splitMethod = BVHAggregate::SplitMethod::SAH3;
    else if (splitMethodName == "hlbvh")
        splitMethod = BVHAggregate::SplitMethod::HLBVH;
    else if (splitMethodName == "middle")
        splitMethod = BVHAggregate::SplitMethod::Middle;
    else if (splitMethodName == "equal")
        splitMethod = BVHAggregate::SplitMethod::EqualCounts;
    else {
        Warning(R"(BVH split method "%s" unknown.  Using "sah".)", splitMethodName);
        splitMethod = BVHAggregate::SplitMethod::SAH;
    }

    int maxPrimsInNode = parameters.GetOneInt("maxnodeprims", 4);
    return new BVHAggregate(std::move(prims), maxPrimsInNode, splitMethod, Options->bvh4);
}

// KdNodeToVisit Definition
struct KdNodeToVisit {
    const KdTreeNode *node;
    Float tMin, tMax;
};

// KdTreeNode Definition
struct alignas(8) KdTreeNode {
    // KdTreeNode Methods
    void InitLeaf(pstd::span<const int> primNums, std::vector<int> *primitiveIndices);

    void InitInterior(int axis, int aboveChild, Float s) {
        split = s;
        flags = axis | (aboveChild << 2);
    }

    Float SplitPos() const { return split; }
    int nPrimitives() const { return flags >> 2; }
    int SplitAxis() const { return flags & 3; }
    bool IsLeaf() const { return (flags & 3) == 3; }
    int AboveChild() const { return flags >> 2; }

    union {
        Float split;                 // Interior
        int onePrimitiveIndex;       // Leaf
        int primitiveIndicesOffset;  // Leaf
    };

  private:
    uint32_t flags;
};

// EdgeType Definition
enum class EdgeType { Start, End };

// BoundEdge Definition
struct BoundEdge {
    // BoundEdge Public Methods
    BoundEdge() {}

    BoundEdge(Float t, int primNum, bool starting) : t(t), primNum(primNum) {
        type = starting ? EdgeType::Start : EdgeType::End;
    }

    Float t;
    int primNum;
    EdgeType type;
};

STAT_PIXEL_COUNTER("Kd-Tree/Nodes visited", kdNodesVisited);

// KdTreeAggregate Method Definitions
KdTreeAggregate::KdTreeAggregate(std::vector<Primitive> p, int isectCost,
                                 int traversalCost, Float emptyBonus, int maxPrims,
                                 int maxDepth)
    : isectCost(isectCost),
      traversalCost(traversalCost),
      maxPrims(maxPrims),
      emptyBonus(emptyBonus),
      primitives(std::move(p)) {
    // Build kd-tree aggregate
    nextFreeNode = nAllocedNodes = 0;
    if (maxDepth <= 0)
        maxDepth = std::round(8 + 1.3f * Log2Int(int64_t(primitives.size())));
    // Compute bounds for kd-tree construction
    std::vector<Bounds3f> primBounds;
    primBounds.reserve(primitives.size());
    for (Primitive &prim : primitives) {
        Bounds3f b = prim.Bounds();
        bounds = Union(bounds, b);
        primBounds.push_back(b);
    }

    // Allocate working memory for kd-tree construction
    std::vector<BoundEdge> edges[3];
    for (int i = 0; i < 3; ++i)
        edges[i].resize(2 * primitives.size());

    std::vector<int> prims0(primitives.size());
    std::vector<int> prims1((maxDepth + 1) * primitives.size());

    // Initialize _primNums_ for kd-tree construction
    std::vector<int> primNums(primitives.size());
    for (size_t i = 0; i < primitives.size(); ++i)
        primNums[i] = i;

    // Start recursive construction of kd-tree
    buildTree(0, bounds, primBounds, primNums, maxDepth, edges, pstd::span<int>(prims0),
              pstd::span<int>(prims1), 0);
}

void KdTreeNode::InitLeaf(pstd::span<const int> primNums,
                          std::vector<int> *primitiveIndices) {
    flags = 3 | (primNums.size() << 2);
    // Store primitive ids for leaf node
    if (primNums.size() == 0)
        onePrimitiveIndex = 0;
    else if (primNums.size() == 1)
        onePrimitiveIndex = primNums[0];
    else {
        primitiveIndicesOffset = primitiveIndices->size();
        for (int pn : primNums)
            primitiveIndices->push_back(pn);
    }
}

void KdTreeAggregate::buildTree(int nodeNum, const Bounds3f &nodeBounds,
                                const std::vector<Bounds3f> &allPrimBounds,
                                pstd::span<const int> primNums, int depth,
                                std::vector<BoundEdge> edges[3], pstd::span<int> prims0,
                                pstd::span<int> prims1, int badRefines) {
    CHECK_EQ(nodeNum, nextFreeNode);
    // Get next free node from _nodes_ array
    if (nextFreeNode == nAllocedNodes) {
        int nNewAllocNodes = std::max(2 * nAllocedNodes, 512);
        KdTreeNode *n = new KdTreeNode[nNewAllocNodes];
        if (nAllocedNodes > 0) {
            std::memcpy(n, nodes, nAllocedNodes * sizeof(KdTreeNode));
            delete[] nodes;
        }
        nodes = n;
        nAllocedNodes = nNewAllocNodes;
    }
    ++nextFreeNode;

    // Initialize leaf node if termination criteria met
    if (primNums.size() <= maxPrims || depth == 0) {
        nodes[nodeNum].InitLeaf(primNums, &primitiveIndices);
        return;
    }

    // Initialize interior node and continue recursion
    // Choose split axis position for interior node
    int bestAxis = -1, bestOffset = -1;
    Float bestCost = Infinity, leafCost = isectCost * primNums.size();
    Float invTotalSA = 1 / nodeBounds.SurfaceArea();
    // Choose which axis to split along
    int axis = nodeBounds.MaxDimension();

    // Choose split along axis and attempt to partition primitives
    int retries = 0;
    size_t nPrimitives = primNums.size();
retrySplit:
    // Initialize edges for _axis_
    for (size_t i = 0; i < nPrimitives; ++i) {
        int pn = primNums[i];
        const Bounds3f &bounds = allPrimBounds[pn];
        edges[axis][2 * i] = BoundEdge(bounds.pMin[axis], pn, true);
        edges[axis][2 * i + 1] = BoundEdge(bounds.pMax[axis], pn, false);
    }
    // Sort _edges_ for _axis_
    std::sort(edges[axis].begin(), edges[axis].begin() + 2 * nPrimitives,
              [](const BoundEdge &e0, const BoundEdge &e1) -> bool {
                  return std::tie(e0.t, e0.type) < std::tie(e1.t, e1.type);
              });

    // Compute cost of all splits for _axis_ to find best
    int nBelow = 0, nAbove = primNums.size();
    for (size_t i = 0; i < 2 * primNums.size(); ++i) {
        if (edges[axis][i].type == EdgeType::End)
            --nAbove;
        Float edgeT = edges[axis][i].t;
        if (edgeT > nodeBounds.pMin[axis] && edgeT < nodeBounds.pMax[axis]) {
            // Compute child surface areas for split at _edgeT_
            Vector3f d = nodeBounds.pMax - nodeBounds.pMin;
            int otherAxis0 = (axis + 1) % 3, otherAxis1 = (axis + 2) % 3;
            Float belowSA =
                2 * (d[otherAxis0] * d[otherAxis1] +
                     (edgeT - nodeBounds.pMin[axis]) * (d[otherAxis0] + d[otherAxis1]));
            Float aboveSA =
                2 * (d[otherAxis0] * d[otherAxis1] +
                     (nodeBounds.pMax[axis] - edgeT) * (d[otherAxis0] + d[otherAxis1]));

            // Compute cost for split at _i_th edge
            Float pBelow = belowSA * invTotalSA, pAbove = aboveSA * invTotalSA;
            Float eb = (nAbove == 0 || nBelow == 0) ? emptyBonus : 0;
            Float cost = traversalCost +
                         isectCost * (1 - eb) * (pBelow * nBelow + pAbove * nAbove);
            // Update best split if this is lowest cost so far
            if (cost < bestCost) {
                bestCost = cost;
                bestAxis = axis;
                bestOffset = i;
            }
        }
        if (edges[axis][i].type == EdgeType::Start)
            ++nBelow;
    }
    CHECK(nBelow == nPrimitives && nAbove == 0);

    // Try to split along another axis if no good splits were found
    if (bestAxis == -1 && retries < 2) {
        ++retries;
        axis = (axis + 1) % 3;
        goto retrySplit;
    }

    // Create leaf if no good splits were found
    if (bestCost > leafCost)
        ++badRefines;
    if ((bestCost > 4 * leafCost && nPrimitives < 16) || bestAxis == -1 ||
        badRefines == 3) {
        nodes[nodeNum].InitLeaf(primNums, &primitiveIndices);
        return;
    }

    // Classify primitives with respect to split
    int n0 = 0, n1 = 0;
    for (int i = 0; i < bestOffset; ++i)
        if (edges[bestAxis][i].type == EdgeType::Start)
            prims0[n0++] = edges[bestAxis][i].primNum;
    for (int i = bestOffset + 1; i < 2 * nPrimitives; ++i)
        if (edges[bestAxis][i].type == EdgeType::End)
            prims1[n1++] = edges[bestAxis][i].primNum;

    // Recursively initialize kd-tree node's children
    Float tSplit = edges[bestAxis][bestOffset].t;
    Bounds3f bounds0 = nodeBounds, bounds1 = nodeBounds;
    bounds0.pMax[bestAxis] = bounds1.pMin[bestAxis] = tSplit;
    buildTree(nodeNum + 1, bounds0, allPrimBounds, prims0.subspan(0, n0), depth - 1,
              edges, prims0, prims1.subspan(n1), badRefines);
    int aboveChild = nextFreeNode;
    nodes[nodeNum].InitInterior(bestAxis, aboveChild, tSplit);
    buildTree(aboveChild, bounds1, allPrimBounds, prims1.subspan(0, n1), depth - 1, edges,
              prims0, prims1.subspan(n1), badRefines);
}

pstd::optional<ShapeIntersection> KdTreeAggregate::Intersect(const Ray &ray,
                                                             Float rayTMax) const {
    // Compute initial parametric range of ray inside kd-tree extent
    Float tMin, tMax;
    if (!bounds.IntersectP(ray.o, ray.d, rayTMax, &tMin, &tMax))
        return {};

    // Prepare to traverse kd-tree for ray
    Vector3f invDir(1 / ray.d.x, 1 / ray.d.y, 1 / ray.d.z);
    constexpr int maxToVisit = 64;
    KdNodeToVisit toVisit[maxToVisit];
    int toVisitIndex = 0;
    int nodesVisited = 0;

    // Traverse kd-tree nodes in order for ray
    pstd::optional<ShapeIntersection> si;
    const KdTreeNode *node = &nodes[0];
    while (node) {
        // Bail out if we found a hit closer than the current node
        if (rayTMax < tMin)
            break;

        ++nodesVisited;
        if (!node->IsLeaf()) {
            // Visit kd-tree interior node
            // Compute parametric distance along ray to split plane
            int axis = node->SplitAxis();
            Float tSplit = (node->SplitPos() - ray.o[axis]) * invDir[axis];

            // Get node child pointers for ray
            const KdTreeNode *firstChild, *secondChild;
            int belowFirst = (ray.o[axis] < node->SplitPos()) ||
                             (ray.o[axis] == node->SplitPos() && ray.d[axis] <= 0);
            if (belowFirst) {
                firstChild = node + 1;
                secondChild = &nodes[node->AboveChild()];
            } else {
                firstChild = &nodes[node->AboveChild()];
                secondChild = node + 1;
            }

            // Advance to next child node, possibly enqueue other child
            if (tSplit > tMax || tSplit <= 0)
                node = firstChild;
            else if (tSplit < tMin)
                node = secondChild;
            else {
                // Enqueue _secondChild_ in todo list
                toVisit[toVisitIndex].node = secondChild;
                toVisit[toVisitIndex].tMin = tSplit;
                toVisit[toVisitIndex].tMax = tMax;
                ++toVisitIndex;

                node = firstChild;
                tMax = tSplit;
            }

        } else {
            // Check for intersections inside leaf node
            int nPrimitives = node->nPrimitives();
            if (nPrimitives == 1) {
                const Primitive &p = primitives[node->onePrimitiveIndex];
                // Check one primitive inside leaf node
                pstd::optional<ShapeIntersection> primSi = p.Intersect(ray, rayTMax);
                if (primSi) {
                    si = primSi;
                    rayTMax = si->tHit;
                }

            } else {
                for (int i = 0; i < nPrimitives; ++i) {
                    int index = primitiveIndices[node->primitiveIndicesOffset + i];
                    const Primitive &p = primitives[index];
                    // Check one primitive inside leaf node
                    pstd::optional<ShapeIntersection> primSi = p.Intersect(ray, rayTMax);
                    if (primSi) {
                        si = primSi;
                        rayTMax = si->tHit;
                    }
                }
            }

            // Grab next node to visit from todo list
            if (toVisitIndex > 0) {
                --toVisitIndex;
                node = toVisit[toVisitIndex].node;
                tMin = toVisit[toVisitIndex].tMin;
                tMax = toVisit[toVisitIndex].tMax;
            } else
                break;
        }
    }
    kdNodesVisited += nodesVisited;
    traversalNodesVisited += nodesVisited;
    return si;
}

bool KdTreeAggregate::IntersectP(const Ray &ray, Float raytMax) const {
    // Compute initial parametric range of ray inside kd-tree extent
    Float tMin, tMax;
    if (!bounds.IntersectP(ray.o, ray.d, raytMax, &tMin, &tMax))
        return false;

    // Prepare to traverse kd-tree for ray
    Vector3f invDir(1 / ray.d.x, 1 / ray.d.y, 1 / ray.d.z);
    constexpr int maxTodo = 64;
    KdNodeToVisit toVisit[maxTodo];
    int toVisitIndex = 0;
    int nodesVisited = 0;
    const KdTreeNode *node = &nodes[0];
    while (node) {
        ++nodesVisited;
        if (node->IsLeaf()) {
            // Check for shadow ray intersections inside leaf node
            int nPrimitives = node->nPrimitives();
            if (nPrimitives == 1) {
                const Primitive &p = primitives[node->onePrimitiveIndex];
                if (p.IntersectP(ray, raytMax)) {
                    kdNodesVisited += nodesVisited;
                    traversalNodesVisited += nodesVisited;
                    return true;
                }
            } else {
                for (int i = 0; i < nPrimitives; ++i) {
                    int primitiveIndex =
                        primitiveIndices[node->primitiveIndicesOffset + i];
                    const Primitive &prim = primitives[primitiveIndex];
                    if (prim.IntersectP(ray, raytMax)) {
                        kdNodesVisited += nodesVisited;
                        traversalNodesVisited += nodesVisited;
                        return true;
                    }
                }
            }

            // Grab next node to process from todo list
            if (toVisitIndex > 0) {
                --toVisitIndex;
                node = toVisit[toVisitIndex].node;
                tMin = toVisit[toVisitIndex].tMin;
                tMax = toVisit[toVisitIndex].tMax;
            } else
                break;
        } else {
            // Process kd-tree interior node

            // Compute parametric distance along ray to split plane
            int axis = node->SplitAxis();
            Float tSplit = (node->SplitPos() - ray.o[axis]) * invDir[axis];

            // Get node children pointers for ray
            const KdTreeNode *firstChild, *secondChild;
            int belowFirst = (ray.o[axis] < node->SplitPos()) ||
                             (ray.o[axis] == node->SplitPos() && ray.d[axis] <= 0);
            if (belowFirst != 0) {
                firstChild = node + 1;
                secondChild = &nodes[node->AboveChild()];
            } else {
                firstChild = &nodes[node->AboveChild()];
                secondChild = node + 1;
            }

            // Advance to next child node, possibly enqueue other child
            if (tSplit > tMax || tSplit <= 0)
                node = firstChild;
            else if (tSplit < tMin)
                node = secondChild;
            else {
                // Enqueue _secondChild_ in todo list
                toVisit[toVisitIndex].node = secondChild;
                toVisit[toVisitIndex].tMin = tSplit;
                toVisit[toVisitIndex].tMax = tMax;
                ++toVisitIndex;
                node = firstChild;
                tMax = tSplit;
            }
        }
    }
    kdNodesVisited += nodesVisited;
    traversalNodesVisited += nodesVisited;
    return false;
}

KdTreeAggregate *KdTreeAggregate::Create(std::vector<Primitive> prims,
                                         const ParameterDictionary &parameters) {
    int isectCost = parameters.GetOneInt("intersectcost", 5);
    int travCost = parameters.GetOneInt("traversalcost", 1);
    Float emptyBonus = parameters.GetOneFloat("emptybonus", 0.5f);
    int maxPrims = parameters.GetOneInt("maxprims", 1);
    int maxDepth = parameters.GetOneInt("maxdepth", -1);
    return new KdTreeAggregate(std::move(prims), isectCost, travCost, emptyBonus,
                               maxPrims, maxDepth);
}

STAT_MEMORY_COUNTER("Memory/BIH", bihTreeBytes);
STAT_COUNTER("BIH/Interior nodes", bihInteriorNodes);
STAT_COUNTER("BIH/Leaf nodes", bihLeafNodes);
STAT_PIXEL_COUNTER("BIH/Nodes visited", bihNodesVisited);

constexpr int MAX_BIH_DEPTH = 64;
constexpr int BIH_BUCKET_COUNT = 12;
constexpr int BIH_SPLIT_COUNT = BIH_BUCKET_COUNT - 1;

// LinearBIHNode Definition
struct LinearBIHNode {
    // Interior: maximum of the left child and minimum of the right child along _axis_
    Float clipPlanes[2];
    int offset;  // interior: first of two adjacent children; leaf: first primitive
    uint16_t nPrimitives;  // 0 -> interior node
    uint8_t axis;
};

struct BIHSplitBucket {
    int count = 0;
    Float minLower = Infinity;
    Float maxUpper = -Infinity;
};

struct BIHNodeToVisit {
    int nodeIndex;
    Float tMin, tMax;
};

static int bih_bucket_index(const Bounds3f &centroidBounds, const Point3f &centroid, int axis) {
    int bucket = BIH_BUCKET_COUNT * centroidBounds.Offset(centroid)[axis];
    return std::min(bucket, BIH_BUCKET_COUNT - 1);
}

static Float widen_up(Float t) {
    return t * (t > 0 ? 1 + 2 * gamma(3) : 1 - 2 * gamma(3));
}

static Float widen_down(Float t) {
    return t * (t > 0 ? 1 - 2 * gamma(3) : 1 + 2 * gamma(3));
}

// Returns false when the ray misses both children of the interior node
static bool descend_bih_node(const LinearBIHNode &node, const Ray &ray, const Vector3f &invDir,
                             const int dirIsNeg[3], Float tMax, int *nodeIndex,
                             Float *nodeTMin, Float *nodeTMax, BIHNodeToVisit *nodesToVisit,
                             int *toVisitCount) {
    int axis = node.axis;
    Float tLeftPlane = (node.clipPlanes[0] - ray.o[axis]) * invDir[axis];
    Float tRightPlane = (node.clipPlanes[1] - ray.o[axis]) * invDir[axis];
    int nearChild = node.offset + dirIsNeg[axis];
    int farChild = node.offset + 1 - dirIsNeg[axis];
    Float nearExit = widen_up(dirIsNeg[axis] ? tRightPlane : tLeftPlane);
    Float farEntry = widen_down(dirIsNeg[axis] ? tLeftPlane : tRightPlane);

    // Argument order keeps NaN plane distances (ray parallel to a plane through its
    // origin) from narrowing the interval
    Float tExit = std::min(*nodeTMax, tMax);
    Float nearTMax = std::min(tExit, nearExit);
    Float farTMin = std::max(*nodeTMin, farEntry);
    bool visitNear = *nodeTMin <= nearTMax;
    bool visitFar = farTMin <= tExit;

    if (visitNear && visitFar) {
        CHECK_LT(*toVisitCount, MAX_BIH_DEPTH);
        nodesToVisit[(*toVisitCount)++] = {farChild, farTMin, tExit};
        *nodeIndex = nearChild;
        *nodeTMax = nearTMax;
    } else if (visitNear) {
        *nodeIndex = nearChild;
        *nodeTMax = nearTMax;
    } else if (visitFar) {
        *nodeIndex = farChild;
        *nodeTMin = farTMin;
        *nodeTMax = tExit;
    }
    return visitNear || visitFar;
}

static bool pop_bih_node(const BIHNodeToVisit *nodesToVisit, int *toVisitCount, Float tMax,
                         int *nodeIndex, Float *nodeTMin, Float *nodeTMax) {
    while (*toVisitCount > 0) {
        const BIHNodeToVisit &entry = nodesToVisit[--*toVisitCount];
        if (entry.tMin <= tMax) {
            *nodeIndex = entry.nodeIndex;
            *nodeTMin = entry.tMin;
            *nodeTMax = entry.tMax;
            return true;
        }
    }
    return false;
}

// BIHAggregate Method Definitions
BIHAggregate::BIHAggregate(std::vector<Primitive> prims, int maxPrimsInNode)
    : maxPrimsInNode(std::min(255, maxPrimsInNode)), primitives(std::move(prims)) {
    CHECK(!primitives.empty());
    std::vector<BVHPrimitive> bihPrimitives(primitives.size());
    for (size_t primIndex = 0; primIndex < primitives.size(); ++primIndex) {
        bihPrimitives[primIndex] = BVHPrimitive(primIndex, primitives[primIndex].Bounds());
        bounds = Union(bounds, bihPrimitives[primIndex].bounds);
    }

    std::vector<LinearBIHNode> linearNodes(1);
    buildRecursive(linearNodes, 0, pstd::span<BVHPrimitive>(bihPrimitives), 0, bounds, 0);

    std::vector<Primitive> orderedPrims(primitives.size());
    for (size_t primIndex = 0; primIndex < primitives.size(); ++primIndex)
        orderedPrims[primIndex] = primitives[bihPrimitives[primIndex].primitiveIndex];
    primitives.swap(orderedPrims);

    nodes = new LinearBIHNode[linearNodes.size()];
    std::copy(linearNodes.begin(), linearNodes.end(), nodes);
    LOG_VERBOSE("BIH created with %d nodes for %d primitives", (int)linearNodes.size(),
                (int)primitives.size());
    bihTreeBytes += linearNodes.size() * sizeof(LinearBIHNode) + sizeof(*this) +
                    primitives.size() * sizeof(primitives[0]);
}

void BIHAggregate::buildRecursive(std::vector<LinearBIHNode> &linearNodes, int nodeIndex,
                                  pstd::span<BVHPrimitive> bihPrimitives, int firstPrimOffset,
                                  const Bounds3f &region, int depth) {
    int primitiveCount = bihPrimitives.size();
    auto makeLeaf = [&]() {
        CHECK_LT(primitiveCount, 65536);
        LinearBIHNode &leaf = linearNodes[nodeIndex];
        leaf.offset = firstPrimOffset;
        leaf.nPrimitives = primitiveCount;
        leaf.axis = 0;
        ++bihLeafNodes;
    };
    Float regionArea = region.SurfaceArea();
    if (primitiveCount <= 1 || depth >= MAX_BIH_DEPTH || regionArea == 0) {
        makeLeaf();
        return;
    }

    Bounds3f centroidBounds;
    for (const BVHPrimitive &prim : bihPrimitives)
        centroidBounds = Union(centroidBounds, prim.Centroid());

    // Child regions are the node region cut by a single plane each, which is exactly
    // what traversal clips the ray interval against
    int bestAxis = -1;
    int bestSplit = -1;
    Float bestCost = Infinity;
    Float bestClipPlanes[2] = {};
    for (int axis = 0; axis < 3; ++axis) {
        if (centroidBounds.pMin[axis] == centroidBounds.pMax[axis])
            continue;

        BIHSplitBucket buckets[BIH_BUCKET_COUNT];
        for (const BVHPrimitive &prim : bihPrimitives) {
            BIHSplitBucket &bucket = buckets[bih_bucket_index(centroidBounds, prim.Centroid(), axis)];
            ++bucket.count;
            bucket.minLower = std::min(bucket.minLower, prim.bounds.pMin[axis]);
            bucket.maxUpper = std::max(bucket.maxUpper, prim.bounds.pMax[axis]);
        }

        int leftCounts[BIH_SPLIT_COUNT];
        Float leftMaxima[BIH_SPLIT_COUNT];
        int leftCount = 0;
        Float leftMax = -Infinity;
        for (int split = 0; split < BIH_SPLIT_COUNT; ++split) {
            leftCount += buckets[split].count;
            leftMax = std::max(leftMax, buckets[split].maxUpper);
            leftCounts[split] = leftCount;
            leftMaxima[split] = leftMax;
        }

        int rightCount = 0;
        Float rightMin = Infinity;
        for (int split = BIH_SPLIT_COUNT - 1; split >= 0; --split) {
            rightCount += buckets[split + 1].count;
            rightMin = std::min(rightMin, buckets[split + 1].minLower);
            if (leftCounts[split] == 0 || rightCount == 0)
                continue;

            Bounds3f leftRegion = region;
            leftRegion.pMax[axis] = std::min(region.pMax[axis], leftMaxima[split]);
            Bounds3f rightRegion = region;
            rightRegion.pMin[axis] = std::max(region.pMin[axis], rightMin);
            Float cost = leftCounts[split] * leftRegion.SurfaceArea() +
                         rightCount * rightRegion.SurfaceArea();
            if (cost < bestCost) {
                bestCost = cost;
                bestAxis = axis;
                bestSplit = split;
                bestClipPlanes[0] = leftRegion.pMax[axis];
                bestClipPlanes[1] = rightRegion.pMin[axis];
            }
        }
    }

    Float splitCost = 1.f / 2.f + bestCost / regionArea;
    bool leafIsCheaper = primitiveCount <= maxPrimsInNode && splitCost >= primitiveCount;
    if (bestAxis < 0 || leafIsCheaper) {
        makeLeaf();
        return;
    }

    auto midIter = std::partition(bihPrimitives.begin(), bihPrimitives.end(),
                                  [&](const BVHPrimitive &prim) {
                                      return bih_bucket_index(centroidBounds, prim.Centroid(),
                                                              bestAxis) <= bestSplit;
                                  });
    int mid = midIter - bihPrimitives.begin();
    CHECK(mid > 0 && mid < primitiveCount);

    int childIndex = linearNodes.size();
    linearNodes.resize(childIndex + 2);
    LinearBIHNode &node = linearNodes[nodeIndex];
    node.clipPlanes[0] = bestClipPlanes[0];
    node.clipPlanes[1] = bestClipPlanes[1];
    node.offset = childIndex;
    node.nPrimitives = 0;
    node.axis = bestAxis;
    ++bihInteriorNodes;

    Bounds3f leftRegion = region;
    leftRegion.pMax[bestAxis] = bestClipPlanes[0];
    Bounds3f rightRegion = region;
    rightRegion.pMin[bestAxis] = bestClipPlanes[1];
    buildRecursive(linearNodes, childIndex, bihPrimitives.subspan(0, mid), firstPrimOffset,
                   leftRegion, depth + 1);
    buildRecursive(linearNodes, childIndex + 1, bihPrimitives.subspan(mid),
                   firstPrimOffset + mid, rightRegion, depth + 1);
}

pstd::optional<ShapeIntersection> BIHAggregate::Intersect(const Ray &ray, Float tMax) const {
    Float nodeTMin, nodeTMax;
    if (!nodes || !bounds.IntersectP(ray.o, ray.d, tMax, &nodeTMin, &nodeTMax))
        return {};
    pstd::optional<ShapeIntersection> si;
    Vector3f invDir(1 / ray.d.x, 1 / ray.d.y, 1 / ray.d.z);
    int dirIsNeg[3] = {int(invDir.x < 0), int(invDir.y < 0), int(invDir.z < 0)};
    BIHNodeToVisit nodesToVisit[MAX_BIH_DEPTH];
    int toVisitCount = 0;
    int nodeIndex = 0;
    int nodesVisited = 0;
    while (true) {
        ++nodesVisited;
        const LinearBIHNode &node = nodes[nodeIndex];
        if (node.nPrimitives > 0) {
            for (int primIndex = 0; primIndex < node.nPrimitives; ++primIndex) {
                pstd::optional<ShapeIntersection> primSi =
                    primitives[node.offset + primIndex].Intersect(ray, tMax);
                if (primSi) {
                    si = primSi;
                    tMax = si->tHit;
                }
            }
        } else if (descend_bih_node(node, ray, invDir, dirIsNeg, tMax, &nodeIndex, &nodeTMin,
                                    &nodeTMax, nodesToVisit, &toVisitCount)) {
            continue;
        }
        if (!pop_bih_node(nodesToVisit, &toVisitCount, tMax, &nodeIndex, &nodeTMin,
                          &nodeTMax))
            break;
    }

    bihNodesVisited += nodesVisited;
    traversalNodesVisited += nodesVisited;
    return si;
}

bool BIHAggregate::IntersectP(const Ray &ray, Float tMax) const {
    Float nodeTMin, nodeTMax;
    if (!nodes || !bounds.IntersectP(ray.o, ray.d, tMax, &nodeTMin, &nodeTMax))
        return false;
    Vector3f invDir(1 / ray.d.x, 1 / ray.d.y, 1 / ray.d.z);
    int dirIsNeg[3] = {int(invDir.x < 0), int(invDir.y < 0), int(invDir.z < 0)};
    BIHNodeToVisit nodesToVisit[MAX_BIH_DEPTH];
    int toVisitCount = 0;
    int nodeIndex = 0;
    int nodesVisited = 0;
    bool hit = false;
    while (!hit) {
        ++nodesVisited;
        const LinearBIHNode &node = nodes[nodeIndex];
        if (node.nPrimitives > 0) {
            for (int primIndex = 0; primIndex < node.nPrimitives && !hit; ++primIndex)
                hit = primitives[node.offset + primIndex].IntersectP(ray, tMax);
        } else if (descend_bih_node(node, ray, invDir, dirIsNeg, tMax, &nodeIndex, &nodeTMin,
                                    &nodeTMax, nodesToVisit, &toVisitCount)) {
            continue;
        }
        if (!hit && !pop_bih_node(nodesToVisit, &toVisitCount, tMax, &nodeIndex, &nodeTMin,
                                  &nodeTMax))
            break;
    }

    bihNodesVisited += nodesVisited;
    traversalNodesVisited += nodesVisited;
    return hit;
}

BIHAggregate *BIHAggregate::Create(std::vector<Primitive> prims,
                                   const ParameterDictionary &parameters) {
    int maxPrimsInNode = parameters.GetOneInt("maxnodeprims", 4);
    return new BIHAggregate(std::move(prims), maxPrimsInNode);
}

Primitive CreateAccelerator(const std::string &name, std::vector<Primitive> prims,
                            const ParameterDictionary &parameters) {
    Primitive accel = nullptr;
    if (name == "bvh")
        accel = BVHAggregate::Create(std::move(prims), parameters);
    else if (name == "kdtree")
        accel = KdTreeAggregate::Create(std::move(prims), parameters);
    else if (name == "bih")
        accel = BIHAggregate::Create(std::move(prims), parameters);
    else
        ErrorExit("%s: accelerator type unknown.", name);

    if (!accel)
        ErrorExit("%s: unable to create accelerator.", name);

    parameters.ReportUnused();
    return accel;
}

}  // namespace pbrt
