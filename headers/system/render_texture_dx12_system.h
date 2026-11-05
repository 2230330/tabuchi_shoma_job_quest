#pragma once

#include "i_render_dx12_system.h"

#include <d3d12.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include <unordered_map>

class ComponentManager;

class RenderTextureDX12System : public IRenderDX12System
{
public:
    RenderTextureDX12System(
        RenderPass render_pass,
        ComponentManager& component_manager);

    ~RenderTextureDX12System() override;

    void RenderDX12(
        ID3D12GraphicsCommandList* cmd_list) override;

private:
    D3D12_GPU_DESCRIPTOR_HANDLE GetTextureSRV(
        ID3D12Device* device,
        ID3D12Resource* texture_buffer);

    ComponentManager& component_manager_;

    struct Vertex
    {
        DirectX::XMFLOAT3 position{ 0.f, 0.f, 0.f };
        DirectX::XMFLOAT4 color{ 1.f, 1.f, 1.f, 1.f };
        DirectX::XMFLOAT2 uv{ 0.f, 0.f };
    };

    struct SpriteDraw
    {
        ID3D12Resource* texture = nullptr;
        UINT start_vertex = 0;
    };

    static constexpr UINT kVerticesPerSprite = 6;
    static constexpr UINT kMaxSprites = 4096;
    static constexpr UINT kMaxTextureSRVs = 256;

    Vertex* mapped_vertex_buffer_ = nullptr;

    Microsoft::WRL::ComPtr<ID3D12Resource> vertex_buffer_;
    D3D12_VERTEX_BUFFER_VIEW vertex_buffer_view_{};

    std::unordered_map<
        ID3D12Resource*,
        D3D12_GPU_DESCRIPTOR_HANDLE
    > texture_srvs_;

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> descriptor_heap_;

    UINT srv_descriptor_size_ = 0;
    UINT next_srv_index_ = 0;
};