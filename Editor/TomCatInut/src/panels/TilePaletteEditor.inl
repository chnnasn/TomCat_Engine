// The palette document, Scene target and focus have independent lifetimes.
void SceneAuthoringEditorsPanel::SetTileTarget(Entity entity)
{
	m_FindInitialTilemap = false;
	m_TileTarget = entity && entity.HasComponent<Tilemap2D>() ? uint64_t(entity.GetUUID()) : 0;
	m_Stroke.clear();
	if (!m_TileTarget) m_BrushArmed = false;
}

Entity SceneAuthoringEditorsPanel::TileBrushTarget()
{
	Entity selected = m_Shared.SelectionContext;
	const auto id = selected ? uint64_t(selected.GetUUID()) : 0;
	if (m_TileSelection != id)
	{
		m_TileSelection = id;
		if (selected && selected.HasComponent<Tilemap2D>()) SetTileTarget(selected);
	}
	if (m_FindInitialTilemap && m_Shared.Context)
	{
		m_FindInitialTilemap = false;
		Entity sole;
		for (auto uuid : m_Shared.Context->GetEntityOrder())
		{
			auto candidate = m_Shared.Context->FindEntityByUUID(uuid);
			if (!candidate || !candidate.HasComponent<Tilemap2D>()) continue;
			if (sole) { sole = {}; break; }
			sole = candidate;
		}
		if (sole) SetTileTarget(sole);
	}
	if (!m_TileTarget || !m_Shared.Context) return {};
	auto entity = m_Shared.Context->FindEntityByUUID(UUID(m_TileTarget));
	if (!entity || !entity.HasComponent<Tilemap2D>()) { SetTileTarget({}); return {}; }
	if (!m_BrushArmed || !m_Shared.Context->IsVisibleInEditorScene(entity)) return {};
	if ((m_Brush.Tool == TilePaletteTool::Paint || m_Brush.Tool == TilePaletteTool::Box ||
		m_Brush.Tool == TilePaletteTool::Fill) && !uint64_t(m_Brush.SpriteHandle)) return {};
	return entity;
}

bool SceneAuthoringEditorsPanel::UpdateTileStroke(bool enabled, std::optional<glm::ivec2> hit)
{
	if (!enabled || (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape)))
	{
		m_BrushArmed = false;
		m_Stroke.clear();
		return false;
	}
	auto target = TileBrushTarget();
	if (!target || !hit) { m_Stroke.clear(); return false; }
	if (ImGui::IsMouseClicked(0)) m_Stroke = { *hit };
	if (m_Stroke.empty()) return false;
	const bool sweep = m_Brush.Tool == TilePaletteTool::Paint || m_Brush.Tool == TilePaletteTool::Erase;
	if (sweep && *hit != m_Stroke.back())
	{
		const auto from = m_Stroke.back(), delta = *hit - from;
		const int steps = std::max(std::abs(delta.x), std::abs(delta.y));
		if (m_Stroke.size() + steps > 65536)
		{
			m_Stroke.clear();
			m_TileMessage = "Stroke exceeds 65,536 cells.";
			return false;
		}
		for (int i=1; i<=steps; ++i)
			m_Stroke.push_back(from + glm::ivec2(glm::round(glm::dvec2(delta)*(double(i)/steps))));
	}
	if (!ImGui::IsMouseReleased(0))
	{
		if (!ImGui::IsMouseDown(0)) m_Stroke.clear();
		else if (!sweep && *hit != m_Stroke.front())
			ImGui::SetTooltip("(%d, %d) -> (%d, %d)",m_Stroke.front().x,m_Stroke.front().y,hit->x,hit->y);
		return false;
	}
	m_TileMessage.clear();
	m_Brush.BoxEnd = m_Brush.MoveDestination = *hit;
	bool changed = false;
	for (auto coordinate : m_Stroke)
	{
		m_Brush.Coordinate = coordinate;
		changed |= ApplyTileTool(target);
	}
	m_Stroke.clear();
	if (changed) m_Shared.MarkModified(true);
	return changed;
}

void SceneAuthoringEditorsPanel::OnTilePaletteImGuiRender(bool* open, bool edit)
{
	m_TilePaletteFocused = false;
	if (open && !*open) return;
	PrepareEditorToolWindow(ImVec2(860,620),ImVec2(420,300));
	const bool visible = BeginEditorWindow("Tile Palette", open);
	m_TilePaletteDocked = ImGui::IsWindowDocked();
	m_TilePaletteFocused = visible && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	if (!visible) { ImGui::End(); return; }
	TileBrushTarget();
	auto& palette = m_Brush;
	auto& doc = m_TilePaletteAssetEditor;
	auto scene = m_Shared.Context;
	auto target = scene && m_TileTarget ? scene->FindEntityByUUID(UUID(m_TileTarget)) : Entity{};
	static constexpr const char* labels[] = {
		"Select", "Move", "Paint", "Box", "Pick", "Erase", "Fill", "Collision"
	};
	ImGui::BeginDisabled(!edit);
	for (int i=0; i<8; ++i)
	{
		const float w = ImGui::CalcTextSize(labels[i]).x + 2*ImGui::GetStyle().FramePadding.x;
		if (i && ImGui::GetItemRectMax().x + w + ImGui::GetStyle().ItemSpacing.x <
			ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) ImGui::SameLine();
		if (ImGui::Selectable(labels[i],m_BrushArmed && int(palette.Tool)==i,0,{w,ImGui::GetFrameHeight()}))
		{
			palette.Tool = TilePaletteTool(i);
			m_BrushArmed = true;
			m_Stroke.clear();
		}
	}
	if (InspectorUI::BeginCombo("Active Tilemap",target ? target.GetName().c_str() : "None"))
	{
		if (ImGui::Selectable("None", !target)) SetTileTarget({});
		if (scene) for (auto id : scene->GetEntityOrder())
		{
			auto e = scene->FindEntityByUUID(id);
			if (!e || !e.HasComponent<Tilemap2D>()) continue;
			const auto label = e.GetName() + "  #" + std::to_string(uint64_t(id));
			if (ImGui::Selectable(label.c_str(),uint64_t(id)==m_TileTarget)) SetTileTarget(e);
		}
		ImGui::EndCombo();
	}
	target = scene && m_TileTarget ? scene->FindEntityByUUID(UUID(m_TileTarget)) : Entity{};
	const auto name = uint64_t(doc.Handle) ? PathToUTF8(doc.Path.filename()) + (doc.Dirty ? " *" : "") : "No Valid Palette";
	if (InspectorUI::BeginCombo("Palette",name.c_str()))
	{
		ImGui::BeginDisabled(doc.Dirty);
		if (ImGui::Selectable("Create New Palette..."))
			CreateDocument(AssetType::TilePalette,m_TileMessage);
		std::vector<std::pair<std::string,AssetHandle>> entries;
		for (auto& [id,meta] : AssetManager::Get().GetRegistry().GetAssets())
			if (!meta.IsMissing && meta.Type == AssetType::TilePalette)
				entries.emplace_back(PathToUTF8(meta.FilePath),id);
		std::sort(entries.begin(),entries.end(),[](auto& l,auto& r){ return l.first<r.first; });
		for (auto& [path,id] : entries)
			if (ImGui::Selectable(path.c_str(),doc.Handle==id) && doc.Handle!=id)
				OpenAuthoringAsset(id,AssetType::TilePalette);
		ImGui::EndDisabled();
		ImGui::EndCombo();
	}
	if (uint64_t(doc.Handle))
	{
		ImGui::Checkbox("Edit Palette",&m_EditPalette);
		ImGui::SameLine();
		ImGui::BeginDisabled(!doc.Loaded || !WritableCinematicAsset(doc.Path));
		if (DocumentCommands::Button("Save")) SaveTilePaletteAsset();
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button("Revert"))
		{
			doc.Dirty = false;
			OpenAuthoringAsset(doc.Handle,AssetType::TilePalette);
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(doc.Dirty);
		if (ImGui::Button("Close Asset"))
		{
			doc = {};
			palette.SpriteHandle = AssetHandle(0);
			m_BrushArmed = false;
		}
		ImGui::EndDisabled();
		if (!doc.Message.empty()) ImGui::TextWrapped("%s",doc.Message.c_str());
		if (doc.Dirty) ImGui::TextDisabled("Save or revert before switching palettes.");
	}
	DraftEditScope history(doc);
	const float extent = 64*InspectorUI::Scale();
	const auto min = ImGui::GetCursorScreenPos();
	const ImVec2 size(ImGui::GetContentRegionAvail().x,std::clamp(ImGui::GetContentRegionAvail().y*.47f,extent*2,extent*6));
	if (ImGui::BeginChild("PaletteTiles",size,true,ImGuiWindowFlags_HorizontalScrollbar))
	{
		if (!uint64_t(doc.Handle)) ImGui::TextDisabled("Create or choose a palette above.");
		else if (doc.Loaded && doc.Asset.Tiles.empty()) ImGui::TextDisabled("Drop a Sprite here or add a tile in Edit Palette.");
		if (doc.Loaded && !doc.Asset.Tiles.empty())
		{
			auto first = doc.Asset.Tiles.front().Coordinate;
			for (const auto& tile : doc.Asset.Tiles)
			{
				first.x = std::min(first.x,tile.Coordinate.x);
				first.y = std::max(first.y,tile.Coordinate.y);
			}
			auto start = ImGui::GetCursorPos();
			int index=0;
			for (const auto& tile : doc.Asset.Tiles)
			{
				const auto offset = glm::dvec2(tile.Coordinate)-glm::dvec2(first);
				const ImVec2 pos(start.x+float(offset.x)*(extent+4),start.y-float(offset.y)*(extent+ImGui::GetTextLineHeight()+12));
				ImGui::SetCursorPos(pos);
				ImGui::PushID(index++);
				if (!ImGui::IsRectVisible({extent,extent+ImGui::GetTextLineHeight()+8}))
					ImGui::Dummy({extent,extent+ImGui::GetTextLineHeight()+8});
				else if (
					DrawSpritePaletteTile(tile.SpriteHandle,AnimatorSpriteLabel(tile.SpriteHandle).c_str(),
						palette.SpriteHandle == tile.SpriteHandle,extent))
				{
					palette.SpriteHandle = tile.SpriteHandle;
					m_BrushArmed = true;
					if (palette.Tool != TilePaletteTool::Box && palette.Tool != TilePaletteTool::Fill)
						palette.Tool = TilePaletteTool::Paint;
				}
				ImGui::PopID();
			}
		}
	}
	ImGui::EndChild();
	if (doc.Loaded && m_EditPalette && WritableCinematicAsset(doc.Path) && ImGui::BeginDragDropTargetCustom(
		ImRect(min,{min.x+size.x,min.y+size.y}),ImGui::GetID("PaletteDrop")))
	{
		if (auto* payload = ImGui::AcceptDragDropPayload(AssetDragDropPayloadID);
			payload && payload->DataSize == sizeof(uint64_t))
		{
			AssetHandle sprite(*static_cast<const uint64_t*>(payload->Data));
			const AssetMetadata* meta=nullptr;
			const AssetSubAsset* child=nullptr;
			if (ResolveSelectableSprite(sprite,meta,child))
			{
				auto& dest=doc.DraftCoordinate;
				const bool occupied=std::any_of(doc.Asset.Tiles.begin(),doc.Asset.Tiles.end(),
					[&](const auto& tile){ return tile.Coordinate==dest; });
				if (occupied)
				{
					doc.DraftSprite=sprite;
					m_TileMessage="Occupied. Choose a free New Coordinate and press +.";
				}
				else
				{
					doc.Asset.Tiles.push_back({dest,sprite});
					doc.Dirty=true;
					if (dest.x<INT_MAX) ++dest.x;
					m_TileMessage.clear();
				}
			}
			else m_TileMessage="Drop a Sprite or Sprite sub-asset.";
		}
		ImGui::EndDragDropTarget();
	}
	if (doc.Loaded && m_EditPalette && WritableCinematicAsset(doc.Path)) DrawTilePaletteAssetEditor();
	if (!m_TileMessage.empty()) ImGui::TextWrapped("%s",m_TileMessage.c_str());
	ImGui::Separator();
	ImGui::Checkbox("Scene Brush",&m_BrushArmed);
	ImGui::SameLine();
	ImGui::TextDisabled("Drag to apply on release. Esc exits.");
	if (!target) ImGui::TextDisabled("Choose an Active Tilemap to paint in Scene.");
	else if (m_BrushArmed && !TileBrushTarget()) ImGui::TextDisabled("Show the target and select a Sprite to paint.");
	if (palette.Tool==TilePaletteTool::Fill) ImGui::Checkbox("Flood Fill Contiguous Only",&m_Contiguous);
	if (ImGui::CollapsingHeader("Default Brush", ImGuiTreeNodeFlags_DefaultOpen))
	{
		DrawAnimatorSpriteField("Brush Sprite",palette.SpriteHandle);
		DrawColorField("Tint",glm::value_ptr(palette.Tint));
		const char* modes[] = {"None","Solid","One Way"};
		int mode = int(palette.Collision);
		if (InspectorUI::Combo("Collision",&mode,modes,3)) palette.Collision=TilemapCollisionMode2D(mode);
		if (target && target.HasComponent<TilemapCollider2D>())
		{
			Entity owner=scene->GetParent(target);
			if (owner && owner.HasComponent<Grid2D>() && !Tilemap2DRuntime::SupportsCollisionMerging(&owner.ReadComponent<Grid2D>()))
				ImGui::TextWrapped("Only rectangular Grids produce runtime Tilemap Collider fixtures.");
		}
		if (target)
		{
			const auto& data=target.ReadComponent<Tilemap2D>();
			ImGui::TextDisabled("Cell (%d, %d)   %zu tiles",palette.Coordinate.x,palette.Coordinate.y,data.Cells.size());
			if (auto* cell=Tilemap2DRuntime::FindCell(data,palette.Coordinate))
				ImGui::TextDisabled("%s   %s",AnimatorSpriteLabel(cell->SpriteHandle).c_str(),modes[std::clamp(int(cell->Collision),0,2)]);
		}
		if (ImGui::TreeNode("Cell Coordinates"))
		{
			InspectorUI::InputInt2("Cell",&palette.Coordinate.x);
			if (palette.Tool==TilePaletteTool::Box || palette.Tool==TilePaletteTool::Collision)
				InspectorUI::InputInt2("Box End",&palette.BoxEnd.x);
			if (palette.Tool==TilePaletteTool::Move) InspectorUI::InputInt2("Move To",&palette.MoveDestination.x);
			ImGui::BeginDisabled(!target);
			if (ImGui::Button("Apply Tool") && ApplyTileTool(target)) m_Shared.MarkModified(true);
			ImGui::EndDisabled();
			ImGui::TreePop();
		}
	}
	ImGui::EndDisabled();
	ImGui::End();
	m_Shared.FinishModificationGesture();
}

bool SceneAuthoringEditorsPanel::ApplyTileTool(Entity entity)
{
	auto& palette = m_Brush;
	auto& tilemap = entity.GetComponent<Tilemap2D>();
	const TilemapCell* selectedCell = Tilemap2DRuntime::FindCell(tilemap,
		palette.Coordinate);
	const int64_t boxMinX = std::min<int64_t>(palette.Coordinate.x,
		palette.BoxEnd.x);
	const int64_t boxMaxX = std::max<int64_t>(palette.Coordinate.x,
		palette.BoxEnd.x);
	const int64_t boxMinY = std::min<int64_t>(palette.Coordinate.y,
		palette.BoxEnd.y);
	const int64_t boxMaxY = std::max<int64_t>(palette.Coordinate.y,
		palette.BoxEnd.y);
	const uint64_t boxWidth = static_cast<uint64_t>(boxMaxX - boxMinX + 1);
	const uint64_t boxHeight = static_cast<uint64_t>(boxMaxY - boxMinY + 1);
	const bool boxAreaValid = boxWidth <= 65536 && boxHeight <= 65536
		&& boxWidth * boxHeight <= 65536;
	const bool missingPaintSprite = (palette.Tool == TilePaletteTool::Paint
		|| palette.Tool == TilePaletteTool::Box
		|| palette.Tool == TilePaletteTool::Fill)
		&& static_cast<uint64_t>(palette.SpriteHandle) == 0;
	// The collision brush can sweep the box defined for Box when its end
	// differs from the start; otherwise it paints the single cell.
	const bool collisionToolBoxes = palette.Tool == TilePaletteTool::Collision
		&& palette.BoxEnd != palette.Coordinate;
	if (missingPaintSprite) { m_TileMessage = "Select a Sprite to paint."; return false; }
	if ((palette.Tool == TilePaletteTool::Box || collisionToolBoxes) && !boxAreaValid)
	{ m_TileMessage = "Box is limited to 65,536 cells."; return false; }
	bool changed = false;
	auto paintCell = [&](glm::ivec2 coordinate)
	{
		TilemapCell cell;
		cell.Coordinate = coordinate;
		cell.SpriteHandle = palette.SpriteHandle;
		cell.Tint = palette.Tint;
		cell.Collision = palette.Collision;
		changed |= Tilemap2DRuntime::SetCell(tilemap, std::move(cell));
	};
	switch (palette.Tool)
	{
		case TilePaletteTool::Select: return false;
		case TilePaletteTool::Eyedropper:
			if (selectedCell)
			{
				palette.SpriteHandle = selectedCell->SpriteHandle;
				palette.Tint = selectedCell->Tint;
				palette.Collision = selectedCell->Collision;
				palette.Tool = TilePaletteTool::Paint;
			}
			break;
		case TilePaletteTool::Move:
			if (selectedCell)
			{
				TilemapCell moved = *selectedCell;
				changed = Tilemap2DRuntime::EraseCell(tilemap,
					palette.Coordinate);
				moved.Coordinate = palette.MoveDestination;
				changed |= Tilemap2DRuntime::SetCell(tilemap, std::move(moved));
			}
			break;
		case TilePaletteTool::Paint:
			paintCell(palette.Coordinate);
			break;
		case TilePaletteTool::Box:
		{
			for (int64_t y = boxMinY; y <= boxMaxY; ++y)
				for (int64_t x = boxMinX; x <= boxMaxX; ++x)
					paintCell({ static_cast<int>(x), static_cast<int>(y) });
			break;
		}
		case TilePaletteTool::Erase:
			changed = Tilemap2DRuntime::EraseCell(tilemap, palette.Coordinate);
			break;
		case TilePaletteTool::Collision:
		{
			// Collision-only brush: existing visual data is preserved,
			// and a cell may exist with no sprite at all (handle 0
			// renders nothing but still participates in merging).
			auto applyCollision = [&](glm::ivec2 coordinate)
			{
				TilemapCell cell;
				if (const TilemapCell* source
					= Tilemap2DRuntime::FindCell(tilemap, coordinate))
					cell = *source;
				cell.Coordinate = coordinate;
				cell.Collision = palette.Collision;
				changed |= Tilemap2DRuntime::SetCell(tilemap,
					std::move(cell));
			};
			if (collisionToolBoxes)
			{
				for (int64_t y = boxMinY; y <= boxMaxY; ++y)
					for (int64_t x = boxMinX; x <= boxMaxX; ++x)
						applyCollision({ static_cast<int>(x),
							static_cast<int>(y) });
			}
			else
				applyCollision(palette.Coordinate);
			break;
		}
		case TilePaletteTool::Fill:
		{
			const AssetHandle replaced = selectedCell
				? selectedCell->SpriteHandle : AssetHandle(0);
			if (static_cast<uint64_t>(replaced) == 0)
			{
				paintCell(palette.Coordinate);
				break;
			}
			std::vector<glm::ivec2> queue;
			if (!m_Contiguous)
			{
				for (const auto& cell : tilemap.Cells)
					if (cell.SpriteHandle == replaced) queue.push_back(cell.Coordinate);
			}
			else
			{
				auto parent=m_Shared.Context->GetParent(entity);
				auto kind=parent && parent.HasComponent<Grid2D>() ?
					parent.ReadComponent<Grid2D>().Layout : GridCellLayout2D::Rectangle;
				std::unordered_set<uint64_t> visited;
				auto enqueue = [&](glm::ivec2 p, int dx, int dy) {
					if ((dx>0 && p.x==INT_MAX) || (dx<0 && p.x==INT_MIN) ||
						(dy>0 && p.y==INT_MAX) || (dy<0 && p.y==INT_MIN)) return;
					p += glm::ivec2(dx,dy);
					if (!visited.insert((uint64_t(uint32_t(p.x))<<32)|uint32_t(p.y)).second) return;
					auto cell = Tilemap2DRuntime::FindCell(tilemap,p);
					if (cell && cell->SpriteHandle==replaced) queue.push_back(p);
				};
				enqueue(palette.Coordinate,0,0);
				for (size_t i=0; i<queue.size() && queue.size()<=65536; ++i)
				{
					auto p=queue[i];
					for (int step : {-1,1})
					{
						enqueue(p,step,0);
						enqueue(p,0,step);
						if (kind==GridCellLayout2D::Hexagon) enqueue(p,(p.y&1)?1:-1,step);
						if (kind==GridCellLayout2D::HexagonFlatTop) enqueue(p,step,(p.x&1)?1:-1);
					}
				}
			}
			if (queue.size()>65536) { m_TileMessage="Fill exceeds 65,536 tiles."; return false; }
			for (auto p : queue) paintCell(p);
			break;
		}
	}
	return changed;
}
