#pragma once
#include "../Core/MarkerPack.h"
namespace PresetsWindow {
void Open();void Close();void Toggle();bool IsOpen();
void Render(std::vector<TacoPack::Pack>&packs,void(*changed)());
}
