/* <editor-fold desc="MIT License">

Copyright(c) 2025-2026 Chris Djali

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

</editor-fold> */

#include <vsg/commands/BindIndexBuffer.h>
#include <vsg/commands/Commands.h>
#include <vsg/commands/Draw.h>
#include <vsg/commands/DrawIndexed.h>
#include <vsg/io/Logger.h>
#include <vsg/io/ReaderWriter.h>
#include <vsg/nodes/Geometry.h>
#include <vsg/nodes/IntersectionProxy.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/nodes/VertexDraw.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <vsg/utils/Intersector.h>
#include <vsg/utils/LineSegmentIntersector.h>

using namespace vsg;

IntersectionProxy::IntersectionProxy(Node* in_original) :
    Inherit(),
    original(in_original),
    proxiedNodePath({original})
{
}

IntersectionProxy::IntersectionProxy(const IntersectionProxy& rhs, const CopyOp& copyop) :
    Inherit(rhs, copyop),
    original(rhs.original),
    proxiedNodePath(rhs.proxiedNodePath)
{
}

IntersectionProxy::~IntersectionProxy() = default;

int IntersectionProxy::compare(const Object& rhs_object) const
{
    int result = Node::compare(rhs_object);
    if (result != 0) return result;

    const auto& rhs = static_cast<decltype(*this)>(rhs_object);
    return compare_pointer(original, rhs.original);
}

void IntersectionProxy::read(Input& input)
{
    Node::read(input);

    input.read("original", original);
    input.readObjects("proxiedNodePath", proxiedNodePath);
}

void IntersectionProxy::write(Output& output) const
{
    Node::write(output);

    output.write("original", original);
    output.writeObjects("proxiedNodePath", proxiedNodePath);
}

BVHIntersectionProxy::BVHIntersectionProxy() :
    Inherit(nullptr),
    internalNodes(),
    bounds(),
    boundingVolumeHeirarchy(NodeRef{0u, 0u}),
    arrayState(nullptr)
{
}

BVHIntersectionProxy::BVHIntersectionProxy(Node* in_original, ArrayState* in_arrayState, const IndexBuffer& in_indexBuffer) :
    Inherit(in_original),
    internalNodes(),
    bounds(),
    boundingVolumeHeirarchy(NodeRef{0u, 0u}),
    arrayState(in_arrayState->cloneArrayState()),
    indexBuffer(in_indexBuffer)
{
    original->accept(*arrayState);
}

BVHIntersectionProxy::BVHIntersectionProxy(const BVHIntersectionProxy& rhs, const CopyOp& copyop) :
    Inherit(rhs, copyop),
    internalNodes(rhs.internalNodes),
    triangles(rhs.triangles),
    bounds(rhs.bounds),
    boundingVolumeHeirarchy(rhs.boundingVolumeHeirarchy),
    triangleMetadata(rhs.triangleMetadata),
    arrayState(rhs.arrayState),
    indexBuffer(rhs.indexBuffer)
{
}

void vsg::BVHIntersectionProxy::rebuild(uint32_t minLeafSize)
{
    internalNodes.clear();
    bounds.reset();

    if (!original)
    {
        warn("Attempting to build BVHIntersectionProxy for null node.");
        return;
    }

    // if instancing is used, accessing the nth triangle is a hassle, so grab them upfront
    std::vector<Triangle> inputTriangles;
    std::vector<TriangleMetadata> metadata;

    if (auto* vertexDraw = ::cast<VertexDraw>(original))
    {
        uint32_t lastIndex = vertexDraw->instanceCount > 1 ? (vertexDraw->firstInstance + vertexDraw->instanceCount) : vertexDraw->firstInstance + 1;
        uint32_t endVertex = vertexDraw->firstVertex + vertexDraw->vertexCount;

        inputTriangles.reserve(vertexDraw->instanceCount * vertexDraw->vertexCount / 3);
        metadata.reserve(inputTriangles.size());

        for (uint32_t instanceIndex = vertexDraw->firstInstance; instanceIndex < lastIndex; ++instanceIndex)
        {
            if (auto vertices = arrayState->vertexArray(instanceIndex, {}, {}))
            {
                for (uint32_t i = vertexDraw->firstVertex; (i + 2) < endVertex; i += 3)
                {
                    inputTriangles.emplace_back(Triangle{
                        vertices->at(i),
                        vertices->at(i + 1) - vertices->at(i),
                        vertices->at(i + 2) - vertices->at(i)
                    });
                    metadata.emplace_back(TriangleMetadata{i, i + 1, i + 2, instanceIndex});
                }
            }
        }
    }
    else if (auto* vertexIndexDraw = ::cast<VertexIndexDraw>(original))
    {
        uint32_t lastIndex = vertexIndexDraw->instanceCount > 1 ? (vertexIndexDraw->firstInstance + vertexIndexDraw->instanceCount) : vertexIndexDraw->firstInstance + 1;
        uint32_t endIndex = vertexIndexDraw->firstIndex + ((vertexIndexDraw->indexCount + 2) / 3) * 3;

        inputTriangles.reserve(vertexIndexDraw->instanceCount * vertexIndexDraw->indexCount / 3);
        metadata.reserve(inputTriangles.size());

        auto getIndex = [&](uint32_t i) -> uint32_t {
            return std::visit([=](auto&& arrayPtr) { return uint32_t((*arrayPtr)[i]); }, indexBuffer);
        };

        for (uint32_t instanceIndex = vertexIndexDraw->firstInstance; instanceIndex < lastIndex; ++instanceIndex)
        {
            if (auto vertices = arrayState->vertexArray(instanceIndex, {}, {}))
            {
                for (uint32_t i = vertexIndexDraw->firstIndex; i < endIndex; i += 3)
                {
                    inputTriangles.emplace_back(Triangle{
                        vertices->at(getIndex(i)),
                        vertices->at(getIndex(i + 1)) - vertices->at(getIndex(i)),
                        vertices->at(getIndex(i + 2)) - vertices->at(getIndex(i))});
                    metadata.emplace_back(TriangleMetadata{getIndex(i), getIndex(i + 1), getIndex(i + 2), instanceIndex});
                }
            }
        }
    }
    else if (auto* draw = ::cast<Draw>(original))
    {
        uint32_t lastIndex = draw->instanceCount > 1 ? (draw->firstInstance + draw->instanceCount) : draw->firstInstance + 1;
        uint32_t endVertex = draw->firstVertex + draw->vertexCount;

        inputTriangles.reserve(draw->instanceCount * draw->vertexCount / 3);
        metadata.reserve(inputTriangles.size());

        for (uint32_t instanceIndex = draw->firstInstance; instanceIndex < lastIndex; ++instanceIndex)
        {
            if (auto vertices = arrayState->vertexArray(instanceIndex, {}, {}))
            {
                for (uint32_t i = draw->firstVertex; (i + 2) < endVertex; i += 3)
                {
                    inputTriangles.emplace_back(Triangle{
                        vertices->at(i),
                        vertices->at(i + 1) - vertices->at(i),
                        vertices->at(i + 2) - vertices->at(i)});
                    metadata.emplace_back(TriangleMetadata{i, i + 1, i + 2, instanceIndex});
                }
            }
        }
    }
    else if (auto* drawIndexed = ::cast<DrawIndexed>(original))
    {
        uint32_t lastIndex = drawIndexed->instanceCount > 1 ? (drawIndexed->firstInstance + drawIndexed->instanceCount) : drawIndexed->firstInstance + 1;
        uint32_t endIndex = drawIndexed->firstIndex + ((drawIndexed->indexCount + 2) / 3) * 3;

        inputTriangles.reserve(drawIndexed->instanceCount * drawIndexed->indexCount / 3);
        metadata.reserve(inputTriangles.size());

        auto getIndex = [&](uint32_t i) -> uint32_t {
            return std::visit([=](auto&& arrayPtr) { return uint32_t((*arrayPtr)[i]); }, indexBuffer);
        };

        for (uint32_t instanceIndex = drawIndexed->firstInstance; instanceIndex < lastIndex; ++instanceIndex)
        {
            if (auto vertices = arrayState->vertexArray(instanceIndex, {}, {}))
            {
                for (uint32_t i = drawIndexed->firstIndex; i < endIndex; i += 3)
                {
                    inputTriangles.emplace_back(Triangle{
                        vertices->at(getIndex(i)),
                        vertices->at(getIndex(i + 1)) - vertices->at(getIndex(i)),
                        vertices->at(getIndex(i + 2)) - vertices->at(getIndex(i))});
                    metadata.emplace_back(TriangleMetadata{getIndex(i), getIndex(i + 1), getIndex(i + 2), instanceIndex});
                }
            }
        }
    }
    else
    {
        warn("Unsupported node type when building BVHIntersectionProxy: ", original->className());
        return;
    }

    if (inputTriangles.size() >= NodeRef::INTERNAL)
    {
        warn("Too many triangles to create BVHIntersectionProxy.");
        return;
    }

    std::vector<vec3> barycenters;
    barycenters.reserve(inputTriangles.size());
    for (const auto& triangle : inputTriangles)
    {
        barycenters.emplace_back(triangle.vertex0 + (triangle.edge1 + triangle.edge2) / 3.f);
        bounds.add(triangle.vertex0);
        bounds.add(triangle.vertex0 + triangle.edge1);
        bounds.add(triangle.vertex0 + triangle.edge2);
    }

    std::vector<size_t> indices;
    indices.reserve(inputTriangles.size());
    for (size_t i = 0; i < inputTriangles.size(); ++i)
    {
        indices.emplace_back(i);
    }

    internalNodes.reserve(inputTriangles.size() / (minLeafSize * 2));
    triangles.reserve(inputTriangles.size());
    triangleMetadata.reserve(inputTriangles.size());

    using itr_t = decltype(indices)::iterator;

    auto computeKDTree = [&](itr_t first, itr_t last, float parentSAH, auto&& computeKDTreeRecursive) -> NodeRef {
        size_t triCount = static_cast<size_t>(std::distance(first, last));

        if (triCount > minLeafSize)
        {
            box baryBound;
            for (itr_t itr = first; itr != last; ++itr)
            {
                baryBound.add(barycenters[*itr]);
            }
            vec3 range = baryBound.max - baryBound.min;
            size_t axisIndex = 0;
            itr_t midpoint;

            float best = std::numeric_limits<float>::infinity();

            box leftBound, rightBound;

            for (size_t trialAxis = 0; trialAxis < 3; ++trialAxis)
            {
                constexpr size_t binCount = 128;
                std::array<box, binCount> binBounds{};
                std::array<uint32_t, binCount> binSizes{};
                float binScale = binCount / range[trialAxis];
                for (itr_t itr = first; itr != last; ++itr)
                {
                    size_t binIndex = std::min(binCount - 1, static_cast<size_t>((barycenters[*itr][trialAxis] - baryBound.min[trialAxis]) * binScale));
                    ++binSizes[binIndex];
                    binBounds[binIndex].add(inputTriangles[*itr].vertex0);
                    binBounds[binIndex].add(inputTriangles[*itr].vertex0 + inputTriangles[*itr].edge1);
                    binBounds[binIndex].add(inputTriangles[*itr].vertex0 + inputTriangles[*itr].edge2);
                }
                box boundAccumulator;
                uint32_t sizeAccumulator = 0;
                std::array<float, binCount> leftAreas{};
                std::array<uint32_t, binCount> leftSizes{};
                for (size_t i = 0; i < binCount; ++i)
                {
                    sizeAccumulator += binSizes[i];
                    leftSizes[i] = sizeAccumulator;
                    boundAccumulator.add(binBounds[i]);
                    leftAreas[i] = boundAccumulator.surfaceArea();
                }
                boundAccumulator.reset();
                std::array<float, binCount> rightAreas{};
                for (size_t i = binCount; i > 0; --i)
                {
                    boundAccumulator.add(binBounds[i - 1]);
                    rightAreas[i - 1] = boundAccumulator.surfaceArea();
                }
                binScale = range[trialAxis] / binCount;
                for (size_t i = 0; i < binCount; ++i)
                {
                    float surfaceHeuristic = leftSizes[i] * leftAreas[i] + (triCount - leftSizes[i]) * rightAreas[i];
                    if (leftSizes[i] > 0 && leftSizes[i] < triCount && surfaceHeuristic < best)
                    {
                        best = surfaceHeuristic;
                        axisIndex = trialAxis;
                        midpoint = first + leftSizes[i];

                        leftBound.reset();
                        rightBound.reset();
                        for (size_t j = 0; j < binCount; ++j)
                        {
                            if (j <= i)
                                leftBound.add(binBounds[j]);
                            else
                                rightBound.add(binBounds[j]);
                        }
                    }
                }
            }

            if (best < parentSAH)
            {
                std::nth_element(first, midpoint, last, [&, axisIndex](const size_t& lhs, const size_t& rhs) { return barycenters[lhs][axisIndex] < barycenters[rhs][axisIndex]; });
                internalNodes.emplace_back(InternalNode{{{{leftBound, computeKDTreeRecursive(first, midpoint, best, computeKDTreeRecursive)}, {rightBound, computeKDTreeRecursive(midpoint, last, best, computeKDTreeRecursive)}}}});
                return NodeRef{NodeRef::INTERNAL, static_cast<uint32_t>(internalNodes.size() - 1)};
            }
        }

        size_t oldSize = triangles.size();
        for (itr_t itr = first; itr != last; ++itr)
        {
            triangles.emplace_back(inputTriangles[*itr]);
            triangleMetadata.emplace_back(metadata[*itr]);
        }
        return NodeRef{static_cast<uint32_t>(oldSize), static_cast<uint32_t>(oldSize + triCount)};
    };

    boundingVolumeHeirarchy = computeKDTree(indices.begin(), indices.end(), bounds.surfaceArea() * inputTriangles.size(), computeKDTree);
}

bool BVHIntersectionProxy::valid() const
{
    return original != nullptr && bounds.valid();
}

void vsg::BVHIntersectionProxy::intersect(LineSegmentIntersector& lineSegmentIntersector) const
{
    const auto& ls = lineSegmentIntersector.lineSegment();
    const double& maxRatio = lineSegmentIntersector.maxRatio();

    using value_type = double;
    using vec_type = t_vec3<value_type>;
    const value_type epsilon = 1e-10;

    vec_type start(ls.start);

    vec_type d = vec_type(ls.end) - start;
    vec_type inv_d(1.0 / d.x, 1.0 / d.y, 1.0 / d.z);

    auto intersectBox = [&](const box& bound) {
        value_type t1 = (bound.min.x - start.x) * inv_d.x;
        value_type t2 = (bound.max.x - start.x) * inv_d.x;
        value_type tmin = std::min(t1, t2);
        value_type tmax = std::max(t1, t2);
        t1 = (bound.min.y - start.y) * inv_d.y;
        t2 = (bound.max.y - start.y) * inv_d.y;
        tmin = std::max(tmin, std::min(t1, t2));
        tmax = std::min(tmax, std::max(t1, t2));
        t1 = (bound.min.z - start.z) * inv_d.z;
        t2 = (bound.max.z - start.z) * inv_d.z;
        tmin = std::max(tmin, std::min(t1, t2));
        tmax = std::min(tmax, std::max(t1, t2));
        return tmax >= tmin && tmin < maxRatio && tmax > 0.0;
    };

    if (!bounds.valid() || !intersectBox(bounds))
        return;

    auto intersectLeaf = [&](uint32_t begin, uint32_t end) {
        for (size_t i = begin; i < end; ++i)
        {
            const auto& triangle = triangles[i];

            vec_type P = cross(d, vec_type(triangle.edge2));
            value_type det = dot(P, vec_type(triangle.edge1));
            if (det > -epsilon && det < epsilon) continue;

            vec_type T = vec_type(start) - vec_type(triangle.vertex0);
            value_type u2 = dot(P, T);
            if (det * u2 < 0.0 || std::abs(u2) > std::abs(det)) continue;

            vec_type Q = cross(T, vec_type(triangle.edge1));
            value_type v2 = dot(Q, d);
            if (det * v2 < 0.0 || std::abs(u2) + std::abs(v2) > std::abs(det)) continue;

            value_type t2 = dot(Q, vec_type(triangle.edge2));
            if (std::abs(t2) < std::abs(epsilon * det)) continue;

            value_type inv_det = 1.0 / det;

            if (t2 * inv_det > maxRatio) continue;

            value_type r1 = u2 * inv_det;
            value_type r2 = v2 * inv_det;
            value_type r0 = 1.0 - r1 - r2;

            const auto featureMask = lineSegmentIntersector.featureMask;

            dvec3 intersection = dvec3(triangle.vertex0) * double(r0 + r1 + r2) + dvec3(triangle.edge1) * double(r1) + dvec3(triangle.edge2) * double(r2);
            const auto& metadata = triangleMetadata[i];
            DataList arrays;
            if (featureMask & LineSegmentIntersector::ARRAYS)
            {
                arrays.assign(arrayState->arrays.begin(), arrayState->arrays.end());
            }
            auto indexRatios = (featureMask & LineSegmentIntersector::INDEX_RATIOS) ? IndexRatios{{metadata.index0, r0}, {metadata.index1, r1}, {metadata.index2, r2}} : IndexRatios();
            lineSegmentIntersector.add(intersection, double(t2 * inv_det), std::move(indexRatios), metadata.instance, std::move(arrays));
        }
    };

    auto intersectNode = [&](const NodeRef& nodeRef, auto&& intersectNodeRecursive) -> void {
        if (nodeRef.typeOrBegin == NodeRef::INTERNAL)
        {
            const auto& node = internalNodes[nodeRef.indexOrEnd];
            for (const auto& [bound, child] : node.children)
            {
                if (intersectBox(bound))
                {
                    intersectNodeRecursive(child, intersectNodeRecursive);
                }
            }
        }
        else
        {
            intersectLeaf(nodeRef.typeOrBegin, nodeRef.indexOrEnd);
        }
    };

    intersectNode(boundingVolumeHeirarchy, intersectNode);
}

BVHIntersectionProxy::~BVHIntersectionProxy() = default;

int BVHIntersectionProxy::compare(const Object& rhs_object) const
{
    int result = IntersectionProxy::compare(rhs_object);
    if (result != 0) return result;

    const auto& rhs = static_cast<decltype(*this)>(rhs_object);
    // computation of BVH should be deterministic, so if the input is the same and it's actually been computed, we shouldn't need to scan all the nodes
    return compare_value(bounds.valid(), rhs.bounds.valid());
}

void BVHIntersectionProxy::read(Input& input)
{
    IntersectionProxy::read(input);

    uint32_t internalNodeCount;
    input.read("internalNodes", internalNodeCount);
    internalNodes.resize(internalNodeCount);
    for (auto& internalNode : internalNodes)
    {
        input.read("children[0].bound", internalNode.children[0].first);
        input.read("children[0].ref", internalNode.children[0].second.typeOrBegin, internalNode.children[0].second.indexOrEnd);
        input.read("children[1].bound", internalNode.children[1].first);
        input.read("children[1].ref", internalNode.children[1].second.typeOrBegin, internalNode.children[1].second.indexOrEnd);
    }
    uint32_t triangleCount;
    input.read("triangles", triangleCount);
    triangles.resize(triangleCount);
    for (auto& triangle : triangles)
    {
        input.read("triangle", triangle.vertex0, triangle.edge1, triangle.edge2);
    }
    input.read("bounds", bounds);
    input.read("boundingVolumeHeirarchy", boundingVolumeHeirarchy.typeOrBegin, boundingVolumeHeirarchy.indexOrEnd);
    if (input.matchPropertyName("triangleMetadata"))
    {
        triangleMetadata.resize(triangleCount);
        for (auto& metadatum : triangleMetadata)
        {
            input.read("metadatum", metadatum.index0, metadatum.index1, metadatum.index2, metadatum.instance);
        }
    }
    input.readObject("arrayState", arrayState);
    ref_ptr<const Object> inBuffer;
    input.readObject("indexBuffer", inBuffer);
    if (!inBuffer)
        indexBuffer = {};
    else if (inBuffer->is_compatible(typeid(ubyteArray)))
        indexBuffer = ref_ptr(static_cast<const ubyteArray*>(inBuffer.get()));
    else if (inBuffer->is_compatible(typeid(ushortArray)))
        indexBuffer = ref_ptr(static_cast<const ushortArray*>(inBuffer.get()));
    else if (inBuffer->is_compatible(typeid(uintArray)))
        indexBuffer = ref_ptr(static_cast<const uintArray*>(inBuffer.get()));
}

void BVHIntersectionProxy::write(Output& output) const
{
    IntersectionProxy::write(output);

    output.write("internalNodes", static_cast<uint32_t>(internalNodes.size()));
    for (const auto& internalNode : internalNodes)
    {
        output.write("children[0].bound", internalNode.children[0].first);
        output.write("children[0].ref", internalNode.children[0].second.typeOrBegin, internalNode.children[0].second.indexOrEnd);
        output.write("children[1].bound", internalNode.children[1].first);
        output.write("children[1].ref", internalNode.children[1].second.typeOrBegin, internalNode.children[1].second.indexOrEnd);
    }
    output.write("triangles", static_cast<uint32_t>(triangles.size()));
    for (const auto& triangle : triangles)
    {
        output.write("triangle", triangle.vertex0, triangle.edge1, triangle.edge2);
    }
    output.write("bounds", bounds);
    output.write("boundingVolumeHeirarchy", boundingVolumeHeirarchy.typeOrBegin, boundingVolumeHeirarchy.indexOrEnd);
    output.writePropertyName("triangleMetadata");
    for (const auto& metadatum : triangleMetadata)
    {
        output.write("metadatum", metadatum.index0, metadatum.index1, metadatum.index2, metadatum.instance);
    }
    output.writeObject("arrayState", arrayState);
    std::visit([&](auto&& arrayPtr) { output.writeObject("indexBuffer", arrayPtr); }, indexBuffer);
}

BypassIntersectionProxy::BypassIntersectionProxy() :
    Inherit(nullptr),
    target(nullptr)
{
}

BypassIntersectionProxy::BypassIntersectionProxy(Node* in_original, Node* in_target) :
    Inherit(in_original),
    target(in_target)
{
}

BypassIntersectionProxy::BypassIntersectionProxy(const BypassIntersectionProxy& rhs, const CopyOp& copyop) :
    Inherit(rhs, copyop),
    target(rhs.target)
{
}

bool BypassIntersectionProxy::valid() const
{
    return original != nullptr && target != nullptr;
}

void BypassIntersectionProxy::intersect(LineSegmentIntersector& lineSegmentIntersector) const
{
    target->accept(lineSegmentIntersector);
}

BypassIntersectionProxy::~BypassIntersectionProxy() = default;

int BypassIntersectionProxy::compare(const Object& rhs_object) const
{
    int result = IntersectionProxy::compare(rhs_object);
    if (result != 0) return result;

    const auto& rhs = static_cast<decltype(*this)>(rhs_object);

    return compare_pointer(target, rhs.target);
}

void BypassIntersectionProxy::read(Input& input)
{
    IntersectionProxy::read(input);

    input.read("target", target);
}

void BypassIntersectionProxy::write(Output& output) const
{
    IntersectionProxy::write(output);

    output.write("target", target);
}

MultiBypassIntersectionProxy::MultiBypassIntersectionProxy() :
    Inherit(nullptr),
    targets()
{
}

MultiBypassIntersectionProxy::MultiBypassIntersectionProxy(Node* in_original, std::vector<Target>&& in_targets) :
    Inherit(in_original),
    targets(std::move(in_targets))
{
}

MultiBypassIntersectionProxy::MultiBypassIntersectionProxy(const MultiBypassIntersectionProxy& rhs, const CopyOp& copyop) :
    Inherit(rhs, copyop),
    targets(rhs.targets)
{
}

bool MultiBypassIntersectionProxy::valid() const
{
    if (original == nullptr) return false;
    if (targets.empty()) return false;
    for (const auto& target : targets)
    {
        if (target.node == nullptr) return false;
    }
    return true;
}

void MultiBypassIntersectionProxy::intersect(LineSegmentIntersector& lineSegmentIntersector) const
{
    Intersector::NodePath& nodePath = lineSegmentIntersector.nodePath();
    for (const auto& target : targets)
    {
        for (const auto& node : target.nodePath) nodePath.push_back(node);
        target.node->accept(lineSegmentIntersector);
        for (const auto& node [[maybe_unused]] : target.nodePath) nodePath.pop_back();
    }
}

MultiBypassIntersectionProxy::~MultiBypassIntersectionProxy() = default;

int MultiBypassIntersectionProxy::compare(const Object& rhs_object) const
{
    int result = IntersectionProxy::compare(rhs_object);
    if (result != 0) return result;

    const auto& rhs = static_cast<decltype(*this)>(rhs_object);

    if (targets.size() < rhs.targets.size()) return -1;
    if (targets.size() > rhs.targets.size()) return 1;
    if (targets.empty()) return 0;

    auto rhs_itr = rhs.targets.begin();
    for (auto lhs_itr = targets.begin(); lhs_itr != targets.end(); ++lhs_itr, ++rhs_itr)
    {
        if ((result = compare_pointer(lhs_itr->node, rhs_itr->node)) != 0) return result;
        if ((result = compare_pointer_container(lhs_itr->nodePath, rhs_itr->nodePath)) != 0) return result;
    }

    return 0;
}

void MultiBypassIntersectionProxy::read(Input& input)
{
    IntersectionProxy::read(input);

    targets.resize(input.readValue<uint32_t>("targets"));
    for (auto& target : targets)
    {
        input.read("target.node", target.node);
        input.readObjects("target.nodePath", target.nodePath);
    }
}

void MultiBypassIntersectionProxy::write(Output& output) const
{
    IntersectionProxy::write(output);

    output.writeValue<uint32_t>("targets", targets.size());
    for (const auto& target : targets)
    {
        output.write("target.node", target.node);
        output.writeObjects("target.nodePath", target.nodePath);
    }
}

namespace
{
    struct NoBypassDetector : public ConstVisitor
    {
        bool bypassable = true;

        void apply(const Transform&) override { bypassable = false; }
        void apply(const LOD&) override { bypassable = false; }
        void apply(const PagedLOD&) override { bypassable = false; }
        void apply(const CullNode&) override { bypassable = false; }
        void apply(const CullGroup&) override { bypassable = false; }
        void apply(const DepthSorted&) override { bypassable = false; }
        void apply(const Geometry&) override { bypassable = false; }
        void apply(const Draw&) override { bypassable = false; }
        void apply(const DrawIndexed&) override { bypassable = false; }
    };

    std::optional<ref_ptr<IntersectionProxy>> createBypassFor(Node& node, const std::vector<IntersectionOptimizeVisitor::IntersectableDescendant>& intersectableDescendants, IntersectionOptimizeVisitor::BypassCostEstimator& bypassCostEstimator)
    {
        bypassCostEstimator.pathCost = 0;
        for (const auto& [_, path] : intersectableDescendants)
        {
            node.accept(bypassCostEstimator);
            for (const auto* pathNode : path)
                pathNode->accept(bypassCostEstimator);
        }
        if (bypassCostEstimator.pathCost < bypassCostEstimator.threshold) return std::nullopt;

        if (intersectableDescendants.size() > 1)
        {
            IntersectionOptimizeVisitor::NodePath commonPrefix;
            for (size_t i = 0; i < intersectableDescendants.front().nodePath.size(); ++i)
            {
                Node* descendant = intersectableDescendants.front().nodePath[i];
                bool mismatch = false;
                for (const auto& [_, path] : intersectableDescendants)
                {
                    if (path[i] != descendant)
                    {
                        mismatch = true;
                        break;
                    }
                }

                if (mismatch) break;

                commonPrefix.push_back(descendant);
            }

            std::vector<MultiBypassIntersectionProxy::Target> targets;
            targets.reserve(intersectableDescendants.size());

            for (const auto& [descendant, path] : intersectableDescendants)
            {
                targets.push_back({ref_ptr(descendant), {path.begin() + commonPrefix.size(), path.end()}});
            }

            auto mbip = MultiBypassIntersectionProxy::create(&node, std::move(targets));
            mbip->proxiedNodePath.insert(mbip->proxiedNodePath.end(), commonPrefix.begin(), commonPrefix.end());
            return mbip;
        }
        else if (intersectableDescendants.size() > 0)
        {
            const auto& target = intersectableDescendants.front();
            auto bip = BypassIntersectionProxy::create(&node, target.node);
            bip->proxiedNodePath.insert(bip->proxiedNodePath.end(), target.nodePath.begin(), target.nodePath.end());
            return bip;
        }
        return std::nullopt;
    }
}

IntersectionOptimizeVisitor::IntersectionOptimizeVisitor(ref_ptr<ArrayState> initialArrayState, std::unique_ptr<BypassCostEstimator>&& in_bypassCostEstimator):
    bypassCostEstimator(std::move(in_bypassCostEstimator)),
    checkOnly(0)
{
    arrayStateStack.reserve(4);
    arrayStateStack.emplace_back(initialArrayState ? initialArrayState : ArrayState::create());
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(Node& node)
{
    nodePath.push_back(&node);

    node.traverse(*this);

    nodePath.pop_back();

    // cleanup shouldn't be necessary as checkOnly can't be set for the subgraph root
    if (checkOnly)
        return std::nullopt;

    NoBypassDetector nodeNbd;
    node.accept(nodeNbd);

    if (!nodePath.empty())
    {
        NoBypassDetector parentNbd;
        nodePath.back()->accept(parentNbd);

        if (parentNbd.bypassable)
        {

            if (nodeNbd.bypassable)
            {
                auto itr = intersectableDescendants.find(&node);
                if (itr != intersectableDescendants.end())
                {
                    for (auto& [descendant, path] : itr->second)
                    {
                        intersectableDescendants[nodePath.back()].push_back({descendant, {}});
                        auto& newPath = intersectableDescendants[nodePath.back()].back().nodePath;
                        newPath.reserve(path.size() + 1);
                        newPath.push_back(&node);
                        newPath.insert(newPath.end(), path.begin(), path.end());
                    }
                }
            }
            else
            {
                intersectableDescendants[nodePath.back()].push_back({&node, {}});
            }
        }
        else if (nodeNbd.bypassable)
        {
            return createBypassFor(node, intersectableDescendants[&node], *bypassCostEstimator);
        }
    }
    else
    {
        std::optional<ref_ptr<IntersectionProxy>> proxy;

        if (nodeNbd.bypassable)
        {
            proxy = createBypassFor(node, intersectableDescendants[&node], *bypassCostEstimator);
        }

        // We're finished with this scenegraph, get the visitor ready to process the next one
        intersectableDescendants.clear();
        indexBuffer = {};

        return proxy;
    }

    return std::nullopt;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(StateGroup& stategroup)
{
    auto arrayState = stategroup.prototypeArrayState ? stategroup.prototypeArrayState->cloneArrayState(arrayStateStack.back()) : arrayStateStack.back()->cloneArrayState();

    for (auto& statecommand : stategroup.stateCommands)
    {
        statecommand->accept(*arrayState);
    }

    arrayStateStack.emplace_back(arrayState);

    auto replacement = apply(static_cast<Node&>(stategroup));

    arrayStateStack.pop_back();

    return replacement;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(VertexDraw& vertexDraw)
{
    if (checkOnly)
        return std::nullopt;

    auto optimized = BVHIntersectionProxy::create(&vertexDraw, arrayStateStack.back(), IndexBuffer{});
    optimized->rebuild(minLeafSize);

    if (!nodePath.empty())
    {
        intersectableDescendants[nodePath.back()].push_back({optimized, {}});
    }
    return optimized;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(VertexIndexDraw& vertexIndexDraw)
{
    if (vertexIndexDraw.indices) vertexIndexDraw.indices->accept(*this);

    if (checkOnly)
        return std::nullopt;

    auto optimized = BVHIntersectionProxy::create(&vertexIndexDraw, arrayStateStack.back(), indexBuffer);
    optimized->rebuild(minLeafSize);

    if (!nodePath.empty())
    {
        intersectableDescendants[nodePath.back()].push_back({optimized, {}});
    }
    return optimized;
}
std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(Geometry& geometry)
{
    // IntersectionProxy is not a subclass of Command, so cannot be installed as a child of a Geometry instance
    nodePath.push_back(&geometry);

    arrayStateStack.back()->apply(geometry);
    if (geometry.indices) geometry.indices->accept(*this);

    std::vector<ref_ptr<Node>> replacements;
    for (ref_ptr<Command>& command : geometry.commands)
    {
        auto replacement = command->accept(*this);
        if (replacement.has_value() && replacement.value() && replacement.value()->is_compatible(typeid(Node)))
            replacements.emplace_back(static_cast<Node*>(replacement.value().get()));
    }

    nodePath.pop_back();

    if (replacements.empty())
        return std::nullopt;
    else if (replacements.size() == 1)
    {
        auto bip = BypassIntersectionProxy::create(&geometry, replacements.front());
        intersectableDescendants[nodePath.back()].push_back({bip, {}});
        return bip;
    }
    else
    {
        std::vector<MultiBypassIntersectionProxy::Target> targets;
        targets.reserve(replacements.size());
        for (auto& replacement : replacements)
            targets.push_back({std::move(replacement), {}});
        auto mbip = MultiBypassIntersectionProxy::create(&geometry, std::move(targets));
        intersectableDescendants[nodePath.back()].push_back({mbip, {}});
        return mbip;
    }
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(Commands& commands)
{
    // IntersectionProxy is not a subclass of Command, so cannot be installed as a child of a Commands instance
    nodePath.push_back(&commands);

    std::vector<ref_ptr<Node>> replacements;
    for (ref_ptr<Command>& command : commands.children)
    {
        auto replacement = command->accept(*this);
        if (replacement.has_value() && replacement.value() && replacement.value()->is_compatible(typeid(Node)))
            replacements.emplace_back(static_cast<Node*>(replacement.value().get()));
    }

    nodePath.pop_back();

    if (replacements.empty())
        return std::nullopt;
    else if (replacements.size() == 1)
    {
        auto bip = BypassIntersectionProxy::create(&commands, replacements.front());
        intersectableDescendants[nodePath.back()].push_back({bip, {}});
        return bip;
    }
    else
    {
        std::vector<MultiBypassIntersectionProxy::Target> targets;
        targets.reserve(replacements.size());
        for (auto& replacement : replacements)
            targets.push_back({std::move(replacement), {}});
        auto mbip = MultiBypassIntersectionProxy::create(&commands, std::move(targets));
        intersectableDescendants[nodePath.back()].push_back({mbip, {}});
        return mbip;
    }
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(BindVertexBuffers& bvb)
{
    arrayStateStack.back()->apply(bvb);
    return std::nullopt;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(BindIndexBuffer& bib)
{
    bib.indices->accept(*this);
    return std::nullopt;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(BufferInfo& bufferInfo)
{
    bufferInfo.data->accept(*this);
    return std::nullopt;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(ubyteArray& array)
{
    indexBuffer = ref_ptr<const ubyteArray>(&array);
    return std::nullopt;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(ushortArray& array)
{
    indexBuffer = ref_ptr<const ushortArray>(&array);
    return std::nullopt;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(uintArray& array)
{
    indexBuffer = ref_ptr<const uintArray>(&array);
    return std::nullopt;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(Draw& draw)
{
    if (checkOnly)
        return std::nullopt;

    auto optimized = BVHIntersectionProxy::create(&draw, arrayStateStack.back(), IndexBuffer{});
    optimized->rebuild(minLeafSize);

    if (!nodePath.empty())
    {
        intersectableDescendants[nodePath.back()].push_back({optimized, {}});
    }
    return optimized;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(DrawIndexed& drawIndexed)
{
    if (checkOnly)
        return std::nullopt;

    auto optimized = BVHIntersectionProxy::create(&drawIndexed, arrayStateStack.back(), indexBuffer);
    optimized->rebuild(minLeafSize);

    if (!nodePath.empty())
    {
        intersectableDescendants[nodePath.back()].push_back({optimized, {}});
    }
    return optimized;
}

std::optional<ref_ptr<Object>> IntersectionOptimizeVisitor::apply(IntersectionProxy& intersectionProxy)
{
    if (auto arrayState = intersectionProxy.requiredArrayState())
    {
        // if the same proxy is reachable by multiple paths, it might be different shapes,
        // e.g. if the same mesh is used with multiple displacement maps.
        intersectionProxy.original->accept(*arrayStateStack.back());
        if (arrayState->compare(*arrayStateStack.back()) != 0)
        {
            vsg::warn("IntersectionOptimizeVisitor encountered node ", intersectionProxy.original, " reused with incompatible ArrayState. Intersection results may be innacurate.");
        }
    }
    else
    {
        // retraverse to double-check compatibility
        ++checkOnly;
        intersectionProxy.original->accept(*this);
        --checkOnly;
    }
    if (!nodePath.empty())
    {
        intersectableDescendants[nodePath.back()].push_back({&intersectionProxy, {}});
    }
    return std::nullopt;
}
