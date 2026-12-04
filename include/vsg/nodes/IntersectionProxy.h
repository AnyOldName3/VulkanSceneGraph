#pragma once

/* <editor-fold desc="MIT License">

Copyright(c) 2025-2026 Chris Djali

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

</editor-fold> */

#include <vsg/nodes/Node.h>
#include <vsg/state/ArrayState.h>

#include <variant>

namespace vsg
{
    class LineSegmentIntersector;

    /** IntersectionProxy is used instead of a subgraph for vsg::Intersector operations, e.g. to get the same result faster. */
    class VSG_DECLSPEC IntersectionProxy : public Inherit<Node, IntersectionProxy>
    {
    public:
        IntersectionProxy(Node* in_original);
        IntersectionProxy(const IntersectionProxy& rhs, const CopyOp& copyop = {});

        virtual bool valid() const = 0;
        virtual void intersect(LineSegmentIntersector& lineSegmentIntersector) const = 0;
        virtual ref_ptr<const ArrayState> requiredArrayState() const { return nullptr; }

    public:
        int compare(const Object& rhs) const override;

        template<class N, class V>
        static void t_traverse(N& node, V& visitor)
        {
            node.original->accept(visitor);
        }

        void traverse(Visitor& visitor) override { t_traverse(*this, visitor); }
        void traverse(ConstVisitor& visitor) const override { t_traverse(*this, visitor); }
        void traverse(RecordTraversal& visitor) const override { t_traverse(*this, visitor); }
        void traverse(ReplacementVisitor& visitor) override
        {
            if (visitor.tryReplacePointer(original))
            {
                // TODO mark dirty
            }
        }

        void read(Input& input) override;
        void write(Output& output) const override;

        ref_ptr<Node> original;
        std::vector<ref_ptr<const Node>> proxiedNodePath;

    protected:
        virtual ~IntersectionProxy();
    };
    VSG_type_name(vsg::IntersectionProxy);

    /** BVHIntersectionProxy wraps a node with a BVH to accelerate vsg::Intersector operations */
    class VSG_DECLSPEC BVHIntersectionProxy : public Inherit<IntersectionProxy, BVHIntersectionProxy>
    {
    public:
        using IndexBuffer = std::variant<ref_ptr<const ubyteArray>, ref_ptr<const ushortArray>, ref_ptr<const uintArray>>;

        BVHIntersectionProxy();
        BVHIntersectionProxy(Node* in_original, ArrayState* in_arrayState, const IndexBuffer& in_indexBuffer);
        BVHIntersectionProxy(const BVHIntersectionProxy& rhs, const CopyOp& copyop = {});

        void rebuild(uint32_t minLeafSize);

        bool valid() const override;

        void intersect(LineSegmentIntersector& lineSegmentIntersector) const override;

        ref_ptr<const ArrayState> requiredArrayState() const override { return arrayState; }

    public:
        ref_ptr<Object> clone(const CopyOp& copyop = {}) const override { return BVHIntersectionProxy::create(*this, copyop); }
        int compare(const Object& rhs) const override;

        void read(Input& input) override;
        void write(Output& output) const override;

    protected:
        virtual ~BVHIntersectionProxy();

        struct Triangle
        {
            vec3 vertex0;
            vec3 edge1;
            vec3 edge2;
        };
        struct NodeRef
        {
            static constexpr uint32_t INTERNAL = 0xFFFFFFFF;
            uint32_t typeOrBegin;
            uint32_t indexOrEnd;
        };
        struct InternalNode
        {
            std::array<std::pair<box, NodeRef>, 2> children;
        };

        std::vector<InternalNode, allocator_affinity_data<InternalNode>> internalNodes;
        std::vector<Triangle, allocator_affinity_data<Triangle>> triangles;
        box bounds;
        NodeRef boundingVolumeHeirarchy;

        struct TriangleMetadata
        {
            uint32_t index0;
            uint32_t index1;
            uint32_t index2;
            uint32_t instance;
        };

        std::vector<TriangleMetadata, allocator_affinity_data<TriangleMetadata>> triangleMetadata;

        ref_ptr<ArrayState> arrayState;
        IndexBuffer indexBuffer;
    };
    VSG_type_name(vsg::BVHIntersectionProxy);

    /** BypassIntersectionProxy wraps a subgraph to accelerate vsg::Intersector operations by sending them directly to the relevant descendent node */
    class VSG_DECLSPEC BypassIntersectionProxy : public Inherit<IntersectionProxy, BypassIntersectionProxy>
    {
    public:
        BypassIntersectionProxy();
        BypassIntersectionProxy(Node* in_original, Node* in_target);
        BypassIntersectionProxy(const BypassIntersectionProxy& rhs, const CopyOp& copyop = {});

        bool valid() const override;
        void intersect(LineSegmentIntersector& lineSegmentIntersector) const override;

    public:
        ref_ptr<Object> clone(const CopyOp& copyop = {}) const override { return BypassIntersectionProxy::create(*this, copyop); }
        int compare(const Object& rhs) const override;

        void read(Input& input) override;
        void write(Output& output) const override;

    protected:
        virtual ~BypassIntersectionProxy();

        ref_ptr<Node> target;
    };
    VSG_type_name(vsg::BypassIntersectionProxy);

    /** MultiBypassIntersectionProxy wraps a subgraph to accelerate vsg::Intersector operations by sending them directly to the relevant descendent nodes */
    class VSG_DECLSPEC MultiBypassIntersectionProxy : public Inherit<IntersectionProxy, MultiBypassIntersectionProxy>
    {
    public:
        struct Target
        {
            ref_ptr<const Node> node;
            std::vector<ref_ptr<const Node>> nodePath;
        };

        MultiBypassIntersectionProxy();
        MultiBypassIntersectionProxy(Node* in_original, std::vector<Target>&& in_targets = {});
        MultiBypassIntersectionProxy(const MultiBypassIntersectionProxy& rhs, const CopyOp& copyop = {});

        bool valid() const override;
        void intersect(LineSegmentIntersector& lineSegmentIntersector) const override;

    public:
        ref_ptr<Object> clone(const CopyOp& copyop = {}) const override { return MultiBypassIntersectionProxy::create(*this, copyop); }
        int compare(const Object& rhs) const override;

        void read(Input& input) override;
        void write(Output& output) const override;

    protected:
        virtual ~MultiBypassIntersectionProxy();

        std::vector<Target> targets;
    };
    VSG_type_name(vsg::MultiBypassIntersectionProxy);

    /** Visitor to optimise a subgraph for intersection queries
    * Requires that any node accessible via multiple paths is the same shape wherever it's accessed via the same pointer
    * A warning will be printed when that precondition is not met
    */
    class VSG_DECLSPEC IntersectionOptimizeVisitor : public Inherit<ReplacementVisitor, IntersectionOptimizeVisitor>
    {
    public:
        using NodePath = std::vector<Node*>;
        using ArrayStateStack = std::vector<ref_ptr<ArrayState>>;
        using IndexBuffer = std::variant<ref_ptr<const ubyteArray>, ref_ptr<const ushortArray>, ref_ptr<const uintArray>>;
        struct IntersectableDescendant
        {
            Node* node;
            NodePath nodePath;
        };

        // configure when bypass proxies are created
        // applications with concerns other than intersection performance may prefer only especially expensive paths to be bypassed
        struct BypassCostEstimator : public Inherit<ConstVisitor, BypassCostEstimator>
        {
            size_t pathCost = 0;
            size_t threshold = 2;

            void apply(const Node&) override { pathCost += 1; }
            void apply(const StateGroup&) override
            {
                // state groups are particularly expensive for the intersector to handle, so bypass any path with one by default
                pathCost += threshold;
            }
        };
        uint32_t minLeafSize = 4;

        IntersectionOptimizeVisitor(ref_ptr<ArrayState> initialArrayState = {}, std::unique_ptr<BypassCostEstimator>&& in_bypassCostEstimator = std::make_unique<BypassCostEstimator>());

        std::optional<ref_ptr<Object>> apply(Node& node) override;

        std::optional<ref_ptr<Object>> apply(StateGroup& stateGroup) override;

        std::optional<ref_ptr<Object>> apply(VertexDraw& vertexDraw) override;
        std::optional<ref_ptr<Object>> apply(VertexIndexDraw& vertexIndexDraw) override;

        std::optional<ref_ptr<Object>> apply(Geometry& geometry) override;

        std::optional<ref_ptr<Object>> apply(Commands& commands) override;

        std::optional<ref_ptr<Object>> apply(BindVertexBuffers& bvb) override;
        std::optional<ref_ptr<Object>> apply(BindIndexBuffer& bvb) override;
        std::optional<ref_ptr<Object>> apply(BufferInfo& bvb) override;
        std::optional<ref_ptr<Object>> apply(ubyteArray& bvb) override;
        std::optional<ref_ptr<Object>> apply(ushortArray& bvb) override;
        std::optional<ref_ptr<Object>> apply(uintArray& bvb) override;

        std::optional<ref_ptr<Object>> apply(Draw& draw) override;
        std::optional<ref_ptr<Object>> apply(DrawIndexed& drawIndexed) override;

        std::optional<ref_ptr<Object>> apply(IntersectionProxy& intersectionProxy) override;

    protected:
        ArrayStateStack arrayStateStack;
        NodePath nodePath;
        IndexBuffer indexBuffer;
        std::map<const Node*, std::vector<IntersectableDescendant>> intersectableDescendants;
        std::unique_ptr<BypassCostEstimator> bypassCostEstimator;
        uint32_t checkOnly;
    };
    VSG_type_name(vsg::IntersectionOptimizeVisitor);
} // namespace vsg
