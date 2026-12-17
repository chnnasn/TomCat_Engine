#include "TerrainSurfaceTool.h"
#include "../EditorViewportHandles.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/TextureArtifact.h"
#include "TomCat/Scene/TerrainLayerBake.h"
#include "TomCat/Editor/EditorControls.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include <ImGui/imgui.h>
#include <algorithm>
#include <cmath>
#include <fstream>

namespace TomCat {
    namespace {
        using BrushKind = TerrainSurfaceData::Brush;

        std::filesystem::path Sidecar(std::filesystem::path file, const char* extension) {
            return file.replace_extension(extension);
        }

        std::filesystem::path V2DirectoryFor(std::filesystem::path file) {
            return file.replace_extension(".tcterrain2");
        }

        std::string ReadLegacySurface(const std::filesystem::path& file) {
            std::error_code ec;
            if (std::filesystem::file_size(file, ec) != TerrainSurfaceData::Bytes || ec) return {};
            std::ifstream input(file, std::ios::binary);
            return { std::istreambuf_iterator<char>(input), {} };
        }

        bool BakeLayers(const TerrainSurfaceV2& surface, const std::filesystem::path& path,
                        Terrain& t, std::string& error) {
            auto& assets=AssetManager::Get();
            struct Tile { std::array<glm::vec3,64*64> RGB; };
            std::unordered_map<uint64_t,Tile> tiles;
            auto load=[&](AssetHandle handle) {
                if (!uint64_t(handle) || tiles.contains(uint64_t(handle))) return true;
                auto src=assets.GetRegistry().GetFileSystemPath(handle);
                std::ifstream input(src,std::ios::binary|std::ios::ate);
                if (!input || input.tellg()<=0 || input.tellg()>256*1024*1024) {
                    error="Missing or oversized layer texture";
                    return false;
                }
                std::vector<uint8_t> bytes(static_cast<size_t>(input.tellg())), artifact;
                input.seekg(0);
                TextureArtifactView view;
                if (!input.read(reinterpret_cast<char*>(bytes.data()),bytes.size())
                    || !BuildTextureArtifact(bytes,{{"compression","RGBA8"},{"generateMipmaps","false"}},
                                             "editor",artifact,error)
                    || !ParseTextureArtifact(artifact,view,error) || view.Format!=TextureArtifactFormat::RGBA8)
                    return false;
                auto& tile=tiles[uint64_t(handle)];
                auto pixels=view.Mips.front().Bytes;
                for (unsigned y=0;y<64;++y)
                for (unsigned x=0;x<64;++x) {
                    unsigned px=(2*x+1)*view.Width/128, py=(127-2*y)*view.Height/128;
                    size_t i=4*(size_t(py)*view.Width+px);
                    tile.RGB[y*64+x]=glm::vec3(pixels[i],pixels[i+1],pixels[i+2])/255.f;
                }
                return true;
            };
            for (int i=0;i<(surface.EightLayerMode?8:4);++i) {
                const auto& layer=surface.Layers[i];
                if (!load(layer.Albedo) || !load(layer.Normal) || !load(layer.Roughness)) return false;
            }
            TerrainLayerMaps maps;
            if (!maps.Bake(surface,[&](const TerrainPbrLayerRef& l,int x,int y,glm::vec3& color,glm::vec3& detail) {
                int i=y*64+x;
                if (uint64_t(l.Albedo)) color=tiles.at(uint64_t(l.Albedo)).RGB[i];
                if (uint64_t(l.Normal)) {
                    auto n=tiles.at(uint64_t(l.Normal)).RGB[i];
                    detail.x=n.x;
                    detail.y=n.y;
                }
                if (uint64_t(l.Roughness)) detail.z=tiles.at(uint64_t(l.Roughness)).RGB[i].r;
                return true;
            })) { error="Layer texture bake failed"; return false; }

            // Immutable output names keep earlier scene snapshots valid after undo.
            std::array<AssetHandle,4> handles{AssetHandle(0),AssetHandle(0),AssetHandle(0),AssetHandle(0)};
            for (int i=0;i<(surface.EightLayerMode?4:3);++i) {
                const auto& bytes=maps.Png[i];
                uint64_t hash=14695981039346656037ULL;
                for (auto byte:bytes) hash=(hash^byte)*1099511628211ULL;
                auto output=path.parent_path()/path.stem();
                output+="."+std::string(TerrainLayerMaps::Names[i])+"."+std::to_string(hash)+".png";
                std::error_code ec;
                if (!std::filesystem::exists(output,ec)) {
                    if (ec || !FileSystem::WriteFileAtomically(output,
                        {reinterpret_cast<const char*>(bytes.data()),bytes.size()},error)) return false;
                } else {
                    std::ifstream prior(output,std::ios::binary);
                    if (!prior || !std::equal(bytes.begin(),bytes.end(),std::istreambuf_iterator<char>(prior),
                        std::istreambuf_iterator<char>(),[](uint8_t a,char b){return a==uint8_t(b);})){
                        error="Generated layer image changed on disk";
                        return false;
                    }
                }
                handles[i]=assets.ImportAsset(output);
                if (!uint64_t(handles[i]) || !assets.SetImportSettings(handles[i],TerrainLayerMaps::Settings(i))) {
                    error="Layer texture import failed";
                    return false;
                }
            }
            t.LayerColors=handles[0];
            t.LayerNormalsRoughness=handles[1];
            t.Weights0=handles[2];
            t.Weights1=handles[3];
            error.clear();
            return true;
        }

        constexpr const char* names[] = { "Raise / Lower", "Set Height", "Smooth", "PBR Paint", "Holes", "Settings" };

        bool ToolButton(int id, bool active, float width) {
            ImGui::PushID(id);
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
            bool pressed = ImGui::Button("##brush", { width, ImGui::GetFrameHeight() * 1.25f });
            if (active) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", names[id]);
            auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            auto* draw = ImGui::GetWindowDrawList();
            float s = std::min(b.x - a.x, b.y - a.y) / 24.0f;
            auto p = [&](float x, float y) { return ImVec2((a.x + b.x) * 0.5f + x * s, (a.y + b.y) * 0.5f + y * s); };
            auto ink = ImGui::GetColorU32(active ? ImGuiCol_Text : ImGuiCol_TextDisabled);
            auto line = [&](int x, int y, int u, int v) { draw->AddLine(p(float(x), float(y)), p(float(u), float(v)), ink, 1.6f * s); };
            if (id == 0) {
                line(-9, 6, -3, -5); line(-3, -5, 4, 6); line(-9, 6, 6, 6);
                line(5, -8, 5, 0); line(1, -4, 9, -4);
            } else if (id == 1) {
                line(-8, 6, 8, 6); line(-8, -1, 8, -1); line(0, -9, 0, -2); line(-3, -5, 0, -2); line(0, -2, 3, -5);
            } else if (id == 2) {
                for (int y : { -4, 2 }) { line(-9, y + 2, -4, y - 1); line(-4, y - 1, 4, y + 2); line(4, y + 2, 9, y - 1); }
            } else if (id == 3) {
                line(-3, 2, 6, -8); line(0, 4, 9, -6); line(6, -8, 9, -6);
                draw->AddCircleFilled(p(-4, 5), 3.4f * s, ink);
            } else if (id == 4) {
                draw->AddCircle(p(0, 0), 6.5f * s, ink, 16, 1.8f * s);
                line(-4, -4, 4, 4);
            } else {
                for (int i = 0; i < 3; ++i) {
                    int y = i * 6 - 6;
                    line(-8, y, 8, y);
                    draw->AddCircleFilled(p(i == 1 ? -4.0f : 4.0f, float(y)), 2.3f * s, ink);
                }
            }
            ImGui::PopID();
            return pressed;
        }
    }

    bool TerrainSurfaceTool::Write(bool first) {
        if (!data) return false;
        auto& assets = AssetManager::Get();
        auto obj = Sidecar(path, ".obj");
        auto png = Sidecar(path, ".png");
        if (!first && (assets.GetRegistry().GetFileSystemPath(meshId) != obj ||
            assets.GetRegistry().GetFileSystemPath(textureId) != png)) {
            error = "Terrain data moved or changed externally. Reload before saving.";
            return false;
        }

        const uint64_t paintHashNow = data->ComputePaintHash();
        const bool painted = first || paintHashNow != savedPaintHash;

        // 1. Atomic versioned TerrainSurfaceV2 persistence (chunks + holes + PBR layers + manifest)
        std::string v2Err;
        if (!data->SaveToDirectory(v2Dir, &v2Err)) {
            error = "Failed to save Terrain V2 directory: " + v2Err;
            return false;
        }

        // 2. Export baked seamless OBJ mesh (honoring holes) and composite PBR albedo PNG
        if (!FileSystem::WriteFileAtomically(obj, data->ExportObj(), error))
            return false;
        if (painted) {
            auto color = data->BuildCompositeAlbedoPng(false);
            if (!FileSystem::WriteFileAtomically(png, { reinterpret_cast<const char*>(color.data()), color.size() }, error))
                return false;
        }

        auto mesh = assets.ImportAsset(obj);
        auto texture = painted ? assets.ImportAsset(png) : textureId;
        if (!uint64_t(mesh) || !uint64_t(texture) || (!first && (mesh != meshId || texture != textureId))) {
            error = "Terrain import failed. Check the asset files and Console.";
            return false;
        }

        meshId = mesh;
        textureId = texture;
        savedHash = data->ComputeStateHash();
        savedPaintHash = paintHashNow;
        upgradedFromLegacy = false;
        changed = false;
        geometryDirty = true;
        error.clear();
        redraw = true;
        return true;
    }

    Entity TerrainSurfaceTool::Create(Scene& scene, const std::filesystem::path& assets) {
        if (changed || strokeActive) {
            error = "Save or discard the current terrain draft first.";
            return {};
        }
        *this = TerrainSurfaceTool{};
        auto folder = (assets / "Terrain").lexically_normal();
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        if (ec) {
            error = ec.message();
            return {};
        }
        for (int i = 0; i < 10000; ++i) {
            path = folder / (i ? "New Terrain " + std::to_string(i) + ".tcsurface" : "New Terrain.tcsurface");
            v2Dir = V2DirectoryFor(path);
            bool free = true;
            for (const auto& file : { path, v2Dir, Sidecar(path, ".obj"), Sidecar(path, ".png") }) {
                if (std::filesystem::exists(file, ec) || ec ||
                    std::filesystem::exists(AssetRegistry::GetMetadataPath(file), ec) || ec)
                    free = false;
            }
            if (free) break;
            if (i == 9999) {
                error = "No free terrain file name.";
                return {};
            }
        }

        data = std::make_unique<TerrainSurfaceV2>();
        data->Initialize(2, 2, 64, 4.0f);
        chunkLods.assign(data->Chunks.size(), 0u);
        if (!Write(true)) return {};

        auto entity = scene.CreateEntity("Terrain");
        auto& t = entity.AddComponent<Terrain>();
        t.Data = meshId;
        t.Albedo = textureId;
        entity.AddComponent<TerrainCollider>();
        return entity;
    }

    bool TerrainSurfaceTool::Load(Entity e) {
        const auto& t = e.ReadComponent<Terrain>();
        if (t.Data == meshId && t.Albedo == textureId && data) return true;
        if (changed || strokeActive) return false;

        auto meshPath = AssetManager::Get().GetRegistry().GetFileSystemPath(t.Data);
        auto file = Sidecar(meshPath, ".tcsurface");
        auto dir = V2DirectoryFor(meshPath);
        if (file == path && !data) return false;

        *this = TerrainSurfaceTool{};
        path = file;
        v2Dir = dir;

        auto next = std::make_unique<TerrainSurfaceV2>();
        std::error_code ec;
        std::string loadErr;
        if (std::filesystem::exists(v2Dir / "manifest.tcs2", ec) && !ec) {
            if (!next->LoadFromDirectory(v2Dir, &loadErr)) {
                error = "Failed to load Terrain V2 manifest: " + loadErr;
                return false;
            }
            upgradedFromLegacy = false;
        } else {
            TerrainSurfaceData legacy;
            const std::string bytes = ReadLegacySurface(file);
            if (!legacy.Decode(bytes)) {
                error = "Missing or invalid Terrain V2 (.tcterrain2) or legacy .tcsurface asset.";
                return false;
            }
            *next = TerrainSurfaceV2::UpgradeFromTCS1(legacy);
            upgradedFromLegacy = true;
        }

        data = std::move(next);
        chunkLods.assign(data->Chunks.size(), 0u);
        meshId = t.Data;
        textureId = t.Albedo;
        savedHash = data->ComputeStateHash();
        savedPaintHash = data->ComputePaintHash();
        limit = data->MaxHeightMeters();
        height = std::min(height, limit);
        return true;
    }

    bool TerrainSurfaceTool::Save() {
        if (strokeActive) End();
        return (!changed && !upgradedFromLegacy) || Write(false);
    }

    void TerrainSurfaceTool::ResetPreview() {
        redraw = geometryDirty = textureDirty = true;
    }

    void TerrainSurfaceTool::End(bool cancel) {
        if (!strokeActive || !data) return;
        const bool committed = data->EndStroke(cancel);
        strokeActive = false;
        if (cancel)
            ResetPreview();
        else if (committed)
            redraw = true;
        changed = (data->ComputeStateHash() != savedHash) || upgradedFromLegacy;
        connected = false;
        redraw = true;
    }

    void TerrainSurfaceTool::History(bool forward) {
        if (strokeActive || !data) return;
        const bool ok = forward ? data->Redo() : data->Undo();
        if (!ok) return;
        changed = (data->ComputeStateHash() != savedHash) || upgradedFromLegacy;
        limit = data->MaxHeightMeters();
        height = std::min(height, limit);
        ResetPreview();
    }

    void TerrainSurfaceTool::Sync(Entity selected, bool editable) {
        if (!editable || !selected || !selected.HasComponent<Terrain>() ||
            !selected.ReadComponent<Terrain>().Enabled || !selected.GetScene()->IsVisibleInEditorScene(selected)) {
            End(true);
            if (preview.owner) redraw = true;
            preview.owner = nullptr;
            tool = -1;
            return;
        }
        if (preview.owner != selected.GetScene() || preview.entity != uint32_t(selected)) {
            End(true);
            tool = -1;
            preview = {};
            redraw = true;
        }
        if (!Load(selected)) {
            preview.owner = nullptr;
            return;
        }
        preview.owner = selected.GetScene();
        preview.entity = uint32_t(selected);
        preview.world = preview.owner->GetRuntimeRenderTransform(selected.GetUUID());
    }

    const EditorMeshPreview* TerrainSurfaceTool::Preview(Scene& scene, Entity entity) {
        if (!data || preview.owner != &scene || !entity || preview.entity != uint32_t(entity) ||
            !entity.HasComponent<Terrain>() || entity.ReadComponent<Terrain>().Data != meshId)
            return nullptr;
        preview.fallbackOnly = !changed && !strokeActive && !previewChunkLod;
        if (!preview.mesh || geometryDirty) {
            std::vector<Vertex> vertices;
            std::vector<uint32_t> indices;
            if (previewChunkLod) {
                chunkLods.assign(data->Chunks.size(), static_cast<uint32_t>(std::clamp(previewForcedLod, 0, int(TerrainSurfaceV2::MaxLodLevel))));
                if (data->Chunks.size() >= 2 && previewForcedLod > 0)
                    chunkLods[0] = 0u; // Show seamless stitched transition between LOD0 and coarser neighbor
                data->BuildStitchedLodMesh(chunkLods, vertices, indices);
            } else {
                data->BuildFullCollisionMesh(vertices, indices);
            }
            preview.mesh = Mesh::Create(vertices, indices);
            geometryDirty = false;
        }
        if (textureDirty) {
            if (data->ComputePaintHash() != savedPaintHash || upgradedFromLegacy) {
                auto bytes = data->BuildCompositeAlbedoPng(true);
                preview.albedo = Texture2D::Create(bytes.data(), bytes.size(), "TerrainV2Paint.png");
            } else {
                preview.albedo.reset();
            }
            textureDirty = false;
        }
        return &preview;
    }

    bool TerrainSurfaceTool::Inspector(Entity e, bool editable) {
        if (!editable) {
            ImGui::TextWrapped("Select this terrain in a 3D Scene outside Play to edit.");
            return false;
        }
        Sync(e, editable);
        if (!preview.owner || !data) {
            if (changed) {
                ImGui::TextWrapped("Another terrain has an unsaved draft.");
                if (ImGui::Button("Save draft")) Save();
            } else if (!error.empty() && ImGui::Button("Retry")) {
                path.clear();
            }
            if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
            return false;
        }

        if (upgradedFromLegacy)
            ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.30f, 1.0f), "Upgraded from legacy TCS1 -> Terrain V2 (Save to persist .tcterrain2)");

        float available = ImGui::GetContentRegionAvail().x;
        float width = std::min(ImGui::GetFrameHeight() * 1.55f, std::max(1.0f, (available - 5.0f) / 6.0f));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (available - 6.0f * width - 5.0f) / 2.0f));
        for (int i = 0; i < 6; ++i) {
            if (i) ImGui::SameLine(0, 1);
            if (ToolButton(i, i == tool, width)) {
                End();
                tool = tool == i ? -1 : i;
            }
        }
        ImGui::TextUnformatted(tool < 0 ? "No tool selected" : names[tool]);

        bool modified = false;
        if (tool < 0) {
            ImGui::TextDisabled("Select a Terrain V2 tool above (cross-chunk seamless editing enabled).");
        } else if (tool == TerrainSurfaceData::Settings) {
            ImGui::TextWrapped("Terrain V2: %.0f x %.0f m  |  %u x %u chunks (%u cells/chunk, %.1f m spacing)",
                data->TotalWidthX(), data->TotalWidthZ(), data->ChunksX, data->ChunksZ, data->ChunkCells, data->Spacing);
            ImGui::TextDisabled("Samples: %u x %u  |  Holes: %u cells  |  Manifest v%u",
                data->TotalSamplesX(), data->TotalSamplesZ(), data->CountHoleCells(), data->ManifestVersion);

            EditorUI::InputFloat("Max Height", &limit, 0.0f, 0.0f, "%.2f");
            if (ImGui::Button("Apply limit")) {
                if (!data->SetHeightLimitMeters(limit))
                    error = "Use 1 to 655.35 m, above the highest terrain sample.";
                else {
                    height = std::min(height, data->MaxHeightMeters());
                    changed = true;
                    error.clear();
                }
                limit = data->MaxHeightMeters();
            }

            if (EditorUI::Checkbox("Preview Chunked LOD", &previewChunkLod))
                geometryDirty = redraw = true;
            if (previewChunkLod) {
                if (EditorUI::SliderInt("Neighbor LOD Level", &previewForcedLod, 0, int(TerrainSurfaceV2::MaxLodLevel)))
                    geometryDirty = redraw = true;
            }

            auto& t = e.GetComponent<Terrain>();
            const bool canonical=data->ChunksX==2 && data->ChunksZ==2 && data->ChunkCells==64
                && data->Spacing==4.f && data->LocalOrigin==glm::vec3(0);
            ImGui::BeginDisabled(!canonical);
            modified |= EditorUI::Checkbox("Runtime dynamic LOD",&t.DynamicLOD);
            ImGui::EndDisabled();
            if (!canonical) ImGui::TextWrapped("Runtime LOD requires a 129 x 129 grid at 4 m spacing, origin zero.");
            if (ImGui::Button("Save and bake GPU layers") && Save())
                modified |= BakeLayers(*data,path,t,error);
            if (uint64_t(t.LayerColors)) {
                ImGui::TextDisabled("%d GPU layers. Bake again after painting.",uint64_t(t.Weights1)?8:4);
                if (ImGui::Button("Use composite albedo")) {
                    t.LayerColors=t.LayerNormalsRoughness=t.Weights0=t.Weights1=AssetHandle(0);
                    modified=true;
                }
            }
            modified |= EditorUI::Checkbox("Cast Shadows", &t.CastShadows);
            modified |= EditorUI::Checkbox("Receive Shadows", &t.ReceiveShadows);
        } else {
            if (tool == TerrainSurfaceData::SetHeight) {
                EditorUI::InputFloat("Height (m)", &height, 0.0f, 0.0f, "%.2f");
                height = std::isfinite(height) ? std::clamp(height, 0.0f, data->MaxHeightMeters()) : 0.0f;
                if (ImGui::Button("Flatten All")) {
                    data->BeginStroke();
                    data->FlattenAll(height);
                    data->EndStroke(false);
                    changed = true;
                    geometryDirty = redraw = true;
                }
                ImGui::SameLine();
                ImGui::TextDisabled("0 - %.2f m", data->MaxHeightMeters());
            }
            if (tool == TerrainSurfaceData::RaiseLower)
                ImGui::TextWrapped("Drag to raise. Shift + drag to lower toward 0 m.");
            if (tool == TerrainSurfaceData::Holes)
                ImGui::TextWrapped("Drag to dig holes. Shift + drag to fill holes (raycast ignores holes while Shift is held).");
            if (tool == TerrainSurfaceData::Paint) {
                if (EditorUI::Checkbox("8-Layer PBR Mode", &data->EightLayerMode)) {
                    changed = true;
                    textureDirty = redraw = true;
                }
                const int activeLayers = data->EightLayerMode ? 8 : 4;
                layer = std::clamp(layer, 0, activeLayers - 1);
                const char* layerNames[TerrainSurfaceV2::MaxLayers]{};
                for (int i = 0; i < activeLayers; ++i)
                    layerNames[i] = data->Layers[static_cast<size_t>(i)].Name.c_str();
                EditorUI::Combo("PBR Layer", &layer, layerNames, activeLayers);
                auto& activeLayer = data->Layers[static_cast<size_t>(layer)];
                if (EditorUI::Color3("Layer Albedo", &activeLayer.DefaultAlbedo.x)) {
                    changed = true;
                    textureDirty = redraw = true;
                }
                if (EditorUI::SliderFloat("Layer Roughness", &activeLayer.DefaultRoughness, 0.04f, 1.0f, "%.2f"))
                    changed = true;
                if (EditorUI::DragFloat("Tiling Scale", &activeLayer.TilingScale, 0.25f, 0.5f, 128.0f, "%.1f"))
                    changed = true;
            }
            EditorUI::SliderFloat("Brush Size", &radius, data->Spacing, 160.0f, "%.1f m");
            EditorUI::SliderFloat("Strength", &strength, 0.01f, 1.0f, "%.2f");
        }

        const bool canUndo = data->GetUndoDepth() > 0;
        const bool canRedo = data->GetRedoDepth() > 0;
        if (tool >= 0 || changed || upgradedFromLegacy || canUndo || canRedo) {
            ImGui::BeginDisabled(!canUndo);
            if (ImGui::Button("Undo")) History(false);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!canRedo);
            if (ImGui::Button("Redo")) History(true);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!changed && !upgradedFromLegacy);
            if (ImGui::Button("Save")) Save();
            ImGui::EndDisabled();
        }
        if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
        if (changed || !error.empty()) {
            if (ImGui::Button("Reload")) ImGui::OpenPopup("Discard terrain edits?");
            if (ImGui::BeginPopupModal("Discard terrain edits?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                if (ImGui::Button("Discard draft")) {
                    *this = TerrainSurfaceTool{};
                    redraw = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        }
        return modified;
    }

    void TerrainSurfaceTool::Canvas(const EditorViewportHandles& view, bool hover) {
        if (!preview.owner || !data) return;
        auto* draw = ImGui::GetWindowDrawList();
        const int32_t maxX = static_cast<int32_t>(data->TotalCellsX());
        const int32_t maxZ = static_cast<int32_t>(data->TotalCellsZ());
        auto edge = [&](int32_t x, int32_t z, int32_t dx, int32_t dz, int32_t count, ImU32 col, float thickness) {
            glm::vec2 prev{}, p{};
            bool valid = false;
            for (int32_t i = 0; i <= count; ++i, x += dx, z += dz) {
                const glm::vec3 lp = data->LocalOrigin + glm::vec3(x * data->Spacing, data->GetHeightMeters(x, z), z * data->Spacing);
                const bool ok = view.WorldToScreen(glm::vec3(preview.world * glm::vec4(lp, 1.0f)), p);
                if (ok && valid) draw->AddLine({ prev.x, prev.y }, { p.x, p.y }, col, thickness);
                prev = p;
                valid = ok;
            }
        };

        // Outer terrain boundary (orange)
        const ImU32 outerCol = IM_COL32(255, 116, 28, 255);
        edge(0, 0, 1, 0, maxX, outerCol, 2.0f);
        edge(0, 0, 0, 1, maxZ, outerCol, 2.0f);
        edge(0, maxZ, 1, 0, maxX, outerCol, 2.0f);
        edge(maxX, 0, 0, 1, maxZ, outerCol, 2.0f);

        // Internal chunk seams (subtle cyan)
        const ImU32 seamCol = IM_COL32(88, 196, 240, 120);
        for (uint32_t cx = 1; cx < data->ChunksX; ++cx)
            edge(static_cast<int32_t>(cx * data->ChunkCells), 0, 0, 1, maxZ, seamCol, 1.25f);
        for (uint32_t cz = 1; cz < data->ChunksZ; ++cz)
            edge(0, static_cast<int32_t>(cz * data->ChunkCells), 1, 0, maxX, seamCol, 1.25f);

        if (!Active() || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            End(true);
            return;
        }
        Brush(view, hover);
        if (!ImGui::IsMouseDown(0)) End();
    }

    void TerrainSurfaceTool::Brush(const EditorViewportHandles& view, bool hover) {
        auto& io = ImGui::GetIO();
        if (!hover || io.KeyAlt || io.MouseDown[1] || io.MouseDown[2] ||
            std::abs(glm::determinant(preview.world)) < 1e-8f) {
            connected = false;
            return;
        }
        glm::vec2 mouse{ io.MousePos.x, io.MousePos.y };
        glm::vec3 o, d;
        if (!view.ScreenToWorldRay(mouse, o, d)) return;
        const glm::mat4 inv = glm::inverse(preview.world);
        const glm::vec3 localO = glm::vec3(inv * glm::vec4(o, 1.0f));
        const glm::vec3 localD = glm::vec3(inv * glm::vec4(d, 0.0f));
        const bool ignoreHoles = (tool == TerrainSurfaceData::Holes && io.KeyShift);
        const TerrainRaycastHit hit = data->Raycast(localO, localD, 1e6f, ignoreHoles);
        if (!hit.Hit) {
            connected = false;
            return;
        }
        const glm::vec2 center{ hit.Point.x - data->LocalOrigin.x, hit.Point.z - data->LocalOrigin.z };

        auto* draw = ImGui::GetWindowDrawList();
        glm::vec2 prev{}, p{};
        bool valid = false;
        for (int i = 0; i <= 80; ++i) {
            const float a = 6.2831853f * static_cast<float>(i) / 80.0f;
            const glm::vec2 v = center + radius * glm::vec2(std::cos(a), std::sin(a));
            const float y = data->SampleHeightBilinear(v.x, v.y);
            const glm::vec3 lp = data->LocalOrigin + glm::vec3(v.x, y + 0.1f, v.y);
            const bool ok = view.WorldToScreen(glm::vec3(preview.world * glm::vec4(lp, 1.0f)), p);
            if (valid && ok) {
                draw->AddLine({ prev.x, prev.y }, { p.x, p.y }, IM_COL32(0, 0, 0, 155), 4.0f);
                draw->AddLine({ prev.x, prev.y }, { p.x, p.y }, IM_COL32(88, 207, 255, 255), 2.0f);
            }
            prev = p;
            valid = ok;
        }

        if (ImGui::IsMouseClicked(0)) {
            data->BeginStroke();
            strokeActive = true;
            connected = false;
        }
        if (!strokeActive) return;

        const double now = ImGui::GetTime();
        if (connected && glm::length(mouse - lastMouse) < 1.0f &&
            (!ImGui::IsMouseDown(0) || now - lastTime < 0.1 || tool == TerrainSurfaceData::SetHeight))
            return;

        const int steps = connected ? std::max(1, int(std::ceil(glm::length(center - last) / (radius * 0.35f)))) : 1;
        for (int i = 1; i <= steps; ++i) {
            const glm::vec2 c = glm::mix(last, center, float(i) / float(steps));
            if (data->StampStroke(BrushKind(tool), c, radius, strength, height,
                static_cast<uint32_t>(std::max(0, layer)), io.KeyShift)) {
                if (tool == TerrainSurfaceData::Paint) textureDirty = true;
                else geometryDirty = true;
                changed = true;
                redraw = true;
            }
        }
        last = center;
        lastMouse = mouse;
        connected = true;
        lastTime = now;
    }
}
