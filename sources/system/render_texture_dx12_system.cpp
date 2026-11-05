#include"../../headers/system/render_texture_dx12_system.h"

#include<math.h>
#include<D3dx12.h>
#include<iostream>

#include"../../headers/component/component_manager.h"
#include"../../headers/graphics.h"
#include"../../headers/misc.h"
#include"../../headers/root_signature_manager.h"
#include"../../headers/resource_manager.h"
RenderTextureDX12System::RenderTextureDX12System(
	RenderPass render_pass,
	ComponentManager& component_manager)
	: IRenderDX12System(render_pass)
	, component_manager_(component_manager)
{
    ID3D12Device* device = Graphics::Instance().GetDX12Device();
    HRESULT hr = S_OK;

    D3D12_INPUT_ELEMENT_DESC input_element_descs[] =
    {
        {
            "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,
            0, D3D12_APPEND_ALIGNED_ELEMENT,
            D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
        },
        {
            "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT,
            0, D3D12_APPEND_ALIGNED_ELEMENT,
            D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
        },
        {
            "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,
            0, D3D12_APPEND_ALIGNED_ELEMENT,
            D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
        }
    };

    auto vs_blob =
        ResourceManager::Instance().LoadShaderBytecode(
            L"resources/shader/texture_dx12_vs.dxil");

    auto ps_blob =
        ResourceManager::Instance().LoadShaderBytecode(
            L"resources/shader/texture_dx12_ps.dxil");

    D3D12_SHADER_BYTECODE vs_bytecode
    {
        vs_blob->GetBufferPointer(),
        vs_blob->GetBufferSize()
    };

    D3D12_SHADER_BYTECODE ps_bytecode
    {
        ps_blob->GetBufferPointer(),
        ps_blob->GetBufferSize()
    };

    pipeline_state_ = Graphics::Instance().CreatePipelineState(
        RootSignatureManager::Instance().GetRootSignature2D().Get(),
        input_element_descs,
        static_cast<UINT>(_countof(input_element_descs)),
        vs_bytecode,
        ps_bytecode,
        PipelineKind::Transparent);

	// 頂点バッファを生成
	{
		const UINT vertex_buffer_size =
			sizeof(Vertex) * kVerticesPerSprite * kMaxSprites;

		D3D12_HEAP_PROPERTIES heap_properties{};
		heap_properties.Type = D3D12_HEAP_TYPE_UPLOAD;
		heap_properties.CreationNodeMask = 1;
		heap_properties.VisibleNodeMask = 1;

		D3D12_RESOURCE_DESC resource_desc{};
		resource_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		resource_desc.Width = vertex_buffer_size;
		resource_desc.Height = 1;
		resource_desc.DepthOrArraySize = 1;
		resource_desc.MipLevels = 1;
		resource_desc.Format = DXGI_FORMAT_UNKNOWN;
		resource_desc.SampleDesc.Count = 1;
		resource_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

		HRESULT hr = device->CreateCommittedResource(
			&heap_properties,
			D3D12_HEAP_FLAG_NONE,
			&resource_desc,
			D3D12_RESOURCE_STATE_GENERIC_READ,
			nullptr,
			IID_PPV_ARGS(vertex_buffer_.GetAddressOf()));

		_ASSERT_EXPR(SUCCEEDED(hr), HRTrace(hr));

		// CPUから書き込めるようにマップする。
		// リソースの破棄までマップしたまま使用する。
		D3D12_RANGE read_range{ 0, 0 };

		hr = vertex_buffer_->Map(
			0,
			&read_range,
			reinterpret_cast<void**>(&mapped_vertex_buffer_));

		_ASSERT_EXPR(SUCCEEDED(hr), HRTrace(hr));

		vertex_buffer_view_.BufferLocation =
			vertex_buffer_->GetGPUVirtualAddress();

		vertex_buffer_view_.SizeInBytes = vertex_buffer_size;
		vertex_buffer_view_.StrideInBytes = sizeof(Vertex);
	}

	// テクスチャSRV用ディスクリプタヒープ
	{
		D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
		heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		heap_desc.NumDescriptors = kMaxTextureSRVs;
		heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

		HRESULT hr = device->CreateDescriptorHeap(
			&heap_desc,
			IID_PPV_ARGS(descriptor_heap_.GetAddressOf()));

		_ASSERT_EXPR(SUCCEEDED(hr), HRTrace(hr));

		srv_descriptor_size_ =
			device->GetDescriptorHandleIncrementSize(
				D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	}
}

RenderTextureDX12System::~RenderTextureDX12System()
{
	if (vertex_buffer_ && mapped_vertex_buffer_)
	{
		vertex_buffer_->Unmap(0, nullptr);
		mapped_vertex_buffer_ = nullptr;
	}

	texture_srvs_.clear();
}

void RenderTextureDX12System::RenderDX12(
    ID3D12GraphicsCommandList* cmd_list)
{
    if (cmd_list == nullptr ||
        mapped_vertex_buffer_ == nullptr)
    {
        return;
    }

    ID3D12Device* device =
        Graphics::Instance().GetDX12Device();

    const float screen_width =
        Graphics::Instance().GetScreenWidth();

    const float screen_height =
        Graphics::Instance().GetScreenHeight();

    if (screen_width <= 0.f || screen_height <= 0.f)
    {
        return;
    }

    // CPU側で全スプライトの頂点を作成する。
    std::vector<Vertex> vertices;
    std::vector<SpriteDraw> draws;

    vertices.reserve(
        kMaxSprites * kVerticesPerSprite);

    draws.reserve(kMaxSprites);

    component_manager_.ForEach<
        ComponentTextureDX12,
        ComponentLocalToWorld,
        Component2DRect>(
            [&](uint32_t entity_id, 
                ComponentTextureDX12& texture, 
                ComponentLocalToWorld& l2w,
                Component2DRect& rect)
            {
                if (draws.size() >= kMaxSprites)
                {
                    return;
                }

                ID3D12Resource* texture_buffer =
                    texture.value.Get();

                if (texture_buffer == nullptr)
                {
                    return;
                }

                const float x = l2w.value._41;
                const float y = l2w.value._42;

                const float width = rect.width;
                const float height = rect.height;

                // 行列からZ軸回転角を取得する。
                // atan2fの戻り値はラジアン。
                const float angle = std::atan2(
                    l2w.value._21,
                    l2w.value._11);

                const float cosine = std::cos(angle);
                const float sine = std::sin(angle);

                // 回転中心は矩形の中心。
                const float center_x = x + width * 0.5f;
                const float center_y = y + height * 0.5f;

                const float half_width = width * 0.5f;
                const float half_height = height * 0.5f;

                // 回転前の四隅。
                const DirectX::XMFLOAT2 corners[4] =
                {
                    { -half_width, -half_height },
                    { half_width, -half_height },
                    { -half_width,  half_height },
                    { half_width,  half_height }
                };

                DirectX::XMFLOAT2 rotated[4]{};

                for (int i = 0; i < 4; ++i)
                {
                    const float local_x = corners[i].x;
                    const float local_y = corners[i].y;

                    const float rotated_x =
                        local_x * cosine - local_y * sine;

                    const float rotated_y =
                        local_x * sine + local_y * cosine;

                    const float pixel_x =
                        center_x + rotated_x;

                    const float pixel_y =
                        center_y + rotated_y;

                    // ピクセル座標からNDCへ変換する。
                    rotated[i].x =
                        pixel_x / screen_width * 2.f - 1.f;

                    rotated[i].y =
                        1.f - pixel_y / screen_height * 2.f;
                }

                const UINT start_vertex =
                    static_cast<UINT>(vertices.size());

                const DirectX::XMFLOAT4 color{
                    1.f, 1.f, 1.f, 1.f
                };

                // 三角形1
                vertices.push_back({
                    { rotated[0].x, rotated[0].y, 0.f },
                    color,
                    { 0.f, 0.f }
                    });

                vertices.push_back({
                    { rotated[1].x, rotated[1].y, 0.f },
                    color,
                    { 1.f, 0.f }
                    });

                vertices.push_back({
                    { rotated[2].x, rotated[2].y, 0.f },
                    color,
                    { 0.f, 1.f }
                    });

                // 三角形2
                vertices.push_back({
                    { rotated[2].x, rotated[2].y, 0.f },
                    color,
                    { 0.f, 1.f }
                    });

                vertices.push_back({
                    { rotated[1].x, rotated[1].y, 0.f },
                    color,
                    { 1.f, 0.f }
                    });

                vertices.push_back({
                    { rotated[3].x, rotated[3].y, 0.f },
                    color,
                    { 1.f, 1.f }
                    });

                draws.push_back({
                    texture_buffer,
                    start_vertex
                    });
            });

    if (vertices.empty())
    {
        return;
    }

    // CPUで生成した頂点を一度にコピーする。
    const size_t vertex_data_size =
        vertices.size() * sizeof(Vertex);

    std::memcpy(
        mapped_vertex_buffer_,
        vertices.data(),
        vertex_data_size);

    // 描画設定
    cmd_list->SetPipelineState(pipeline_state_.Get());

    // ここは既存実装のルートシグネチャ取得方法を使用する。
    cmd_list->SetGraphicsRootSignature(
        RootSignatureManager::Instance()
        .GetRootSignature2D().Get());

    ID3D12DescriptorHeap* descriptor_heaps[] =
    {
        descriptor_heap_.Get()
    };

    cmd_list->SetDescriptorHeaps(
        1,
        descriptor_heaps);

    cmd_list->IASetVertexBuffers(
        0,
        1,
        &vertex_buffer_view_);

    cmd_list->IASetPrimitiveTopology(
        D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // 各スプライトのテクスチャを設定して描画する。
    for (const SpriteDraw& draw : draws)
    {
        const D3D12_GPU_DESCRIPTOR_HANDLE srv_handle =
            GetTextureSRV(device, draw.texture);

        cmd_list->SetGraphicsRootDescriptorTable(
            k2DTextureTable,
            srv_handle);

        cmd_list->DrawInstanced(
            kVerticesPerSprite,
            1,
            draw.start_vertex,
            0);
    }
}

D3D12_GPU_DESCRIPTOR_HANDLE RenderTextureDX12System::GetTextureSRV(ID3D12Device*device,ID3D12Resource* texture_buffer)
{
	//無効なリソースか否か
	if (texture_buffer == nullptr)
	{
		return {};
	}

	//渡されたテクスチャバッファを所持しているかどうかを確認
	auto it = this->texture_srvs_.find(texture_buffer);
	if (it != texture_srvs_.end())
	{
		return it->second;
	}

	//ディスクリプタヒープの容量確認
	if (next_srv_index_ >= kMaxTextureSRVs)
	{
		throw std::runtime_error("SRV descriptor heap is full");
	}

	//cpu側のディスクリプタハンドルの取得
	D3D12_CPU_DESCRIPTOR_HANDLE cpu_handle =
		descriptor_heap_->GetCPUDescriptorHandleForHeapStart();

	cpu_handle.ptr += static_cast<SIZE_T>(next_srv_index_) * srv_descriptor_size_;

	//GPU側のディスクリプタハンドルを取得
	D3D12_GPU_DESCRIPTOR_HANDLE gpu_handle =
		descriptor_heap_->GetGPUDescriptorHandleForHeapStart();

	gpu_handle.ptr += static_cast<UINT64>(next_srv_index_) * srv_descriptor_size_;

	//テクスチャリソース情報の取得
	D3D12_RESOURCE_DESC resource_desc = texture_buffer->GetDesc();

	//SRVの設定
	D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
	srv_desc.Format = resource_desc.Format;
	srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv_desc.Texture2D.MostDetailedMip = 0;
	srv_desc.Texture2D.MipLevels = resource_desc.MipLevels;
	srv_desc.Texture2D.PlaneSlice = 0;
	srv_desc.Texture2D.ResourceMinLODClamp = 0.0f;
	srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;

	//ディスクリプタヒープにSRVを制作
	device->CreateShaderResourceView(
		texture_buffer,
		&srv_desc,
		cpu_handle
	);

	//リソースとGPUハンドルの対応をキャッシュする
	texture_srvs_.emplace(texture_buffer, gpu_handle);

	++next_srv_index_;

	return gpu_handle;
}
