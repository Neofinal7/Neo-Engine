#include "neo/rendering/ProceduralMesh.h"
#include "neo/core/Log.h"

#include <cstring>
#include <stdexcept>

namespace Neo::Rendering
{
    namespace
    {
        D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
            barrier.Transition.pResource = resource;
            barrier.Transition.StateBefore = before;
            barrier.Transition.StateAfter = after;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            return barrier;
        }

        bool UploadToGpuBuffer(
            ID3D12Device* device,
            ID3D12GraphicsCommandList* commandList,
            const void* sourceData,
            UINT64 byteSize,
            D3D12_RESOURCE_STATES finalState,
            Microsoft::WRL::ComPtr<ID3D12Resource>& outGpuBuffer,
            std::size_t& inOutCapacity,
            std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>* outGarbage)
        {
            if (device == nullptr || commandList == nullptr || sourceData == nullptr || byteSize == 0)
            {
                return false;
            }

            // Reallocate GPU buffer if capacity is insufficient
            if (outGpuBuffer == nullptr || inOutCapacity < byteSize)
            {
                if (outGpuBuffer != nullptr && outGarbage != nullptr)
                {
                    outGarbage->push_back(outGpuBuffer);
                }
                outGpuBuffer.Reset();

                const UINT64 allocatedSize = (byteSize + 65535ull) & ~65535ull; // Align to 64KB

                D3D12_HEAP_PROPERTIES defaultHeap{};
                defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

                D3D12_RESOURCE_DESC bufferDesc{};
                bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                bufferDesc.Width = allocatedSize;
                bufferDesc.Height = 1;
                bufferDesc.DepthOrArraySize = 1;
                bufferDesc.MipLevels = 1;
                bufferDesc.SampleDesc.Count = 1;
                bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

                HRESULT hr = device->CreateCommittedResource(
                    &defaultHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &bufferDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    nullptr,
                    IID_PPV_ARGS(&outGpuBuffer));

                if (FAILED(hr))
                {
                    NEO_LOG_ERRORF("ProceduralMesh", "Failed to create GPU buffer of size %llu bytes. HRESULT=0x%08X", allocatedSize, hr);
                    return false;
                }

                inOutCapacity = static_cast<std::size_t>(allocatedSize);
            }
            else
            {
                // Transition existing buffer to copy destination
                const D3D12_RESOURCE_BARRIER toCopy = TransitionBarrier(outGpuBuffer.Get(), finalState, D3D12_RESOURCE_STATE_COPY_DEST);
                commandList->ResourceBarrier(1, &toCopy);
            }

            // Create upload staging buffer
            D3D12_HEAP_PROPERTIES uploadHeap{};
            uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

            D3D12_RESOURCE_DESC uploadDesc{};
            uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            uploadDesc.Width = byteSize;
            uploadDesc.Height = 1;
            uploadDesc.DepthOrArraySize = 1;
            uploadDesc.MipLevels = 1;
            uploadDesc.SampleDesc.Count = 1;
            uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            Microsoft::WRL::ComPtr<ID3D12Resource> stagingBuffer;
            HRESULT hr = device->CreateCommittedResource(
                &uploadHeap,
                D3D12_HEAP_FLAG_NONE,
                &uploadDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr,
                IID_PPV_ARGS(&stagingBuffer));

            if (FAILED(hr))
            {
                NEO_LOG_ERRORF("ProceduralMesh", "Failed to create upload staging buffer. HRESULT=0x%08X", hr);
                return false;
            }

            void* mapped = nullptr;
            hr = stagingBuffer->Map(0, nullptr, &mapped);
            if (FAILED(hr) || mapped == nullptr)
            {
                NEO_LOG_ERROR("ProceduralMesh", "Failed to map upload staging buffer.");
                return false;
            }

            std::memcpy(mapped, sourceData, static_cast<std::size_t>(byteSize));
            stagingBuffer->Unmap(0, nullptr);

            commandList->CopyBufferRegion(outGpuBuffer.Get(), 0, stagingBuffer.Get(), 0, byteSize);

            const D3D12_RESOURCE_BARRIER toFinal = TransitionBarrier(outGpuBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
            commandList->ResourceBarrier(1, &toFinal);

            if (outGarbage != nullptr)
            {
                outGarbage->push_back(stagingBuffer);
            }

            return true;
        }
    }

    DynamicMeshBuffer::~DynamicMeshBuffer()
    {
        Release();
    }

    void DynamicMeshBuffer::Release()
    {
        vertexBuffer_.Reset();
        indexBuffer_.Reset();
        vbView_ = {};
        ibView_ = {};
        vertexCount_ = 0;
        indexCount_ = 0;
        vertexCapacityBytes_ = 0;
        indexCapacityBytes_ = 0;
        bounds_ = {};
    }

    bool DynamicMeshBuffer::Initialize(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* commandList,
        const void* vertexData,
        std::size_t vertexByteSize,
        std::size_t vertexStride,
        const std::uint32_t* indexData,
        std::size_t indexCount,
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>* outStagingGarbage)
    {
        return Update(
            device,
            commandList,
            vertexData,
            vertexByteSize,
            vertexStride,
            indexData,
            indexCount,
            outStagingGarbage);
    }

    bool DynamicMeshBuffer::Update(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* commandList,
        const void* vertexData,
        std::size_t vertexByteSize,
        std::size_t vertexStride,
        const std::uint32_t* indexData,
        std::size_t indexCount,
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>* outStagingGarbage)
    {
        if (device == nullptr || commandList == nullptr || vertexData == nullptr || vertexByteSize == 0 || indexData == nullptr || indexCount == 0 || vertexStride == 0)
        {
            return false;
        }

        const UINT64 indexByteSize = static_cast<UINT64>(indexCount * sizeof(std::uint32_t));

        // Upload vertex buffer
        if (!UploadToGpuBuffer(
            device,
            commandList,
            vertexData,
            vertexByteSize,
            D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER,
            vertexBuffer_,
            vertexCapacityBytes_,
            outStagingGarbage))
        {
            return false;
        }

        // Upload index buffer
        if (!UploadToGpuBuffer(
            device,
            commandList,
            indexData,
            indexByteSize,
            D3D12_RESOURCE_STATE_INDEX_BUFFER,
            indexBuffer_,
            indexCapacityBytes_,
            outStagingGarbage))
        {
            return false;
        }

        vertexCount_ = static_cast<std::uint32_t>(vertexByteSize / vertexStride);
        indexCount_ = static_cast<std::uint32_t>(indexCount);

        vbView_.BufferLocation = vertexBuffer_->GetGPUVirtualAddress();
        vbView_.SizeInBytes = static_cast<UINT>(vertexByteSize);
        vbView_.StrideInBytes = static_cast<UINT>(vertexStride);

        ibView_.BufferLocation = indexBuffer_->GetGPUVirtualAddress();
        ibView_.SizeInBytes = static_cast<UINT>(indexByteSize);
        ibView_.Format = DXGI_FORMAT_R32_UINT;

        return true;
    }
}
