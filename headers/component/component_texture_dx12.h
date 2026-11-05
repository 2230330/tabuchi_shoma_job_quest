#pragma once
#include"i_component.h"

#include<d3d12.h>
#include<wrl.h>

//DX12のテクスチャ情報を所持するコンポーネント
struct ComponentTextureDX12 :public IComponent
{
	Microsoft::WRL::ComPtr<ID3D12Resource>value;
};