#pragma once

#include "TomCat/Scene/CharacterAnimationAdvanced.h"

namespace TomCat {

	class HumanoidAvatarPanel
	{
	public:
		HumanoidAvatarPanel();

		void OnImGuiRender(bool* open);

		HumanoidAvatarAsset& GetAvatar() { return m_Avatar; }

	private:
		HumanoidAvatarAsset m_Avatar;
		HumanoidValidationReport m_Validation;
	};

} // namespace TomCat
