#include "Shalltear/Editor/ComponentMenu.h"
#include "Shalltear/Editor/EditorExtensions.h"
#include "Shalltear/Editor/EditorIcons.h"

#include "Shalltear/TerrainPhysics3D/TerrainCollider.h"

namespace Shalltear::TerrainPhysics3DEditor {

	namespace {

		constexpr std::string_view ColliderMark = "engine://Icons/Components/TerrainCollider.svg";

	} // anonymous namespace

	void RegisterEditorExtensions(const void* owner) {
		EditorIcons::ComponentIcons::Register(TerrainCollider::GetReflectType()->name, ColliderMark, owner);
		ComponentMenu::Register(TerrainCollider::GetReflectType()->name, "Terrain", owner);
	}

} // namespace Shalltear::TerrainPhysics3DEditor

SLT_IMPLEMENT_EDITOR_EXTENSIONS(&Shalltear::TerrainPhysics3DEditor::RegisterEditorExtensions)
