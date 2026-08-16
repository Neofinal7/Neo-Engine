#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>
#include <string>
#include <d3d12.h>
#include <wrl/client.h>

namespace Neo::Rendering
{
    struct ProceduralBounds
    {
        std::array<float, 3> min{ 1e30f, 1e30f, 1e30f };
        std::array<float, 3> max{ -1e30f, -1e30f, -1e30f };
        bool valid = false;

        void Expand(const std::array<float, 3>& point)
        {
            if (!valid)
            {
                min = point;
                max = point;
                valid = true;
                return;
            }
            min[0] = std::min(min[0], point[0]);
            min[1] = std::min(min[1], point[1]);
            min[2] = std::min(min[2], point[2]);
            max[0] = std::max(max[0], point[0]);
            max[1] = std::max(max[1], point[1]);
            max[2] = std::max(max[2], point[2]);
        }
    };

    struct ProceduralVertex
    {
        std::array<float, 3> position{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> normal{ 0.0f, 1.0f, 0.0f };
        std::array<float, 4> tangent{ 1.0f, 0.0f, 0.0f, 1.0f };
        std::array<float, 2> uv{ 0.0f, 0.0f };
        std::array<float, 4> color{ 1.0f, 1.0f, 1.0f, 1.0f }; // RGB: tint / albedo multiplier, A: Ambient Occlusion factor (0.0 to 1.0)
    };

    struct VoxelVertex
    {
        std::array<float, 3> position{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> normal{ 0.0f, 1.0f, 0.0f };
        std::array<float, 2> uv{ 0.0f, 0.0f };
        float ambientOcclusion = 1.0f;     // 0.0 (dark corner) to 1.0 (fully open)
        std::uint32_t textureLayer = 0;   // Texture2DArray layer index
        std::array<float, 4> tintColor{ 1.0f, 1.0f, 1.0f, 1.0f }; // Biome foliage/grass tint
    };

    class ProceduralMeshData
    {
    public:
        std::vector<ProceduralVertex> vertices;
        std::vector<std::uint32_t> indices;
        ProceduralBounds bounds;

        void Clear()
        {
            vertices.clear();
            indices.clear();
            bounds = {};
        }

        void Reserve(std::size_t vertexCapacity, std::size_t indexCapacity)
        {
            vertices.reserve(vertexCapacity);
            indices.reserve(indexCapacity);
        }

        void AddVertex(const ProceduralVertex& vertex)
        {
            vertices.push_back(vertex);
            bounds.Expand(vertex.position);
        }

        void AddTriangle(std::uint32_t i0, std::uint32_t i1, std::uint32_t i2)
        {
            indices.push_back(i0);
            indices.push_back(i1);
            indices.push_back(i2);
        }

        void AddQuad(
            const ProceduralVertex& v0,
            const ProceduralVertex& v1,
            const ProceduralVertex& v2,
            const ProceduralVertex& v3)
        {
            const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
            AddVertex(v0);
            AddVertex(v1);
            AddVertex(v2);
            AddVertex(v3);

            AddTriangle(base + 0, base + 1, base + 2);
            AddTriangle(base + 0, base + 2, base + 3);
        }

        void CalculateBounds()
        {
            bounds = {};
            for (const auto& v : vertices)
            {
                bounds.Expand(v.position);
            }
        }
    };

    class DynamicMeshBuffer
    {
    public:
        DynamicMeshBuffer() = default;
        ~DynamicMeshBuffer();

        bool Initialize(
            ID3D12Device* device,
            ID3D12GraphicsCommandList* commandList,
            const void* vertexData,
            std::size_t vertexByteSize,
            std::size_t vertexStride,
            const std::uint32_t* indexData,
            std::size_t indexCount,
            std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>* outStagingGarbage = nullptr);

        bool Update(
            ID3D12Device* device,
            ID3D12GraphicsCommandList* commandList,
            const void* vertexData,
            std::size_t vertexByteSize,
            std::size_t vertexStride,
            const std::uint32_t* indexData,
            std::size_t indexCount,
            std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>* outStagingGarbage = nullptr);

        void Release();

        bool IsValid() const noexcept { return vertexBuffer_ != nullptr && indexCount_ > 0; }
        const D3D12_VERTEX_BUFFER_VIEW& VertexBufferView() const noexcept { return vbView_; }
        const D3D12_INDEX_BUFFER_VIEW& IndexBufferView() const noexcept { return ibView_; }
        std::uint32_t IndexCount() const noexcept { return indexCount_; }
        std::uint32_t VertexCount() const noexcept { return vertexCount_; }
        const ProceduralBounds& Bounds() const noexcept { return bounds_; }
        void SetBounds(const ProceduralBounds& bounds) noexcept { bounds_ = bounds; }

        ID3D12Resource* VertexBuffer() const noexcept { return vertexBuffer_.Get(); }
        ID3D12Resource* IndexBuffer() const noexcept { return indexBuffer_.Get(); }

        template <typename SubmeshType>
        SubmeshType ToSubmesh(std::size_t materialIndex = 0) const
        {
            SubmeshType submesh{};
            submesh.vertexBuffer = vertexBuffer_;
            submesh.indexBuffer = indexBuffer_;
            submesh.vertexBufferView = vbView_;
            submesh.indexBufferView = ibView_;
            submesh.indexCount = indexCount_;
            submesh.materialIndex = materialIndex;
            submesh.localBounds.min = { bounds_.min[0], bounds_.min[1], bounds_.min[2] };
            submesh.localBounds.max = { bounds_.max[0], bounds_.max[1], bounds_.max[2] };
            submesh.localBounds.valid = bounds_.valid;
            return submesh;
        }

    private:
        Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer_{};
        Microsoft::WRL::ComPtr<ID3D12Resource> indexBuffer_{};
        D3D12_VERTEX_BUFFER_VIEW vbView_{};
        D3D12_INDEX_BUFFER_VIEW ibView_{};
        std::uint32_t vertexCount_ = 0;
        std::uint32_t indexCount_ = 0;
        std::size_t vertexCapacityBytes_ = 0;
        std::size_t indexCapacityBytes_ = 0;
        ProceduralBounds bounds_{};
    };
}
