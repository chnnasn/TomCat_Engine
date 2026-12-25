#include "TerrainSurfaceTool.h"
#include "../DocumentCommands.h"
#include "TerrainRoad.h"
#include "../EditorViewportHandles.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/TextureArtifact.h"
#include "TomCat/Editor/EditorControls.h"
#include "TomCat/Scene/TerrainLayerBake.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include "TomCat/Utils/PlatformUtils.h"
#include <ImGui/imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <unordered_map>

namespace TomCat {
    namespace {
        using BrushKind = TerrainSurfaceData::Brush;
        using ToolTab = TerrainSurfaceTool::ToolTab;
        using PaintTool = TerrainSurfaceTool::PaintTool;

        constexpr const char* kTabNames[] = { "Tiles", "Paint", "Settings" };
        constexpr const char* kTabTooltips[] = {
            "Add, batch-expand, or remove terrain tiles in Scene view",
            "Sculpt heights, stamp heightmaps, paint PBR textures, or paint holes",
            "Configure tile size, resolution, LOD, shadows, and heightmap import/export"
        };
        constexpr const char* kPaintToolNames[] = {
            "Raise / Lower",
            "Set Height",
            "Smooth Height",
            "Stamp Terrain",
            "Paint Texture",
            "Paint Holes",
            "Grade Road"
        };
        constexpr const char* kInitModeNames[] = { "Continue Boundary", "Flat", "Heightmap" };
        constexpr const char* kResLabels[] = { "65 x 65", "129 x 129", "257 x 257", "513 x 513" };
        constexpr uint32_t kResCells[] = { 64, 128, 256, 512 };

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

        std::string FormatMemoryBytes(uint64_t bytes) {
            char buf[64];
            if (bytes >= 1024ULL * 1024ULL)
                std::snprintf(buf, sizeof(buf), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
            else
                std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
            return buf;
        }

        int CellsToResIndex(uint32_t cells) {
            for (int i = 0; i < 4; ++i)
                if (kResCells[i] == cells) return i;
            return 0;
        }

        void ReadOnlyRow(const char* label, const char* value) {
            EditorUI::Label(label);
            ImGui::AlignTextToFramePadding();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", value);
            ImGui::PopTextWrapPos();
        }

        void WrappedHint(const char* text) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", text);
            ImGui::PopStyleColor();
        }

        bool DrawSectionHeader(const char* title, bool defaultOpen) {
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding;
            if (defaultOpen) flags |= ImGuiTreeNodeFlags_DefaultOpen;
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f * EditorUI::Scale(), 3.0f * EditorUI::Scale()));
            const bool open = ImGui::CollapsingHeader(title, flags);
            ImGui::PopStyleVar();
            return open;
        }

        bool DrawSegmentedTabBar(ToolTab& activeTab) {
            const float s = EditorUI::Scale();
            const float avail = std::max(1.0f, ImGui::GetContentRegionAvail().x);
            const float btnH = ImGui::GetFrameHeight() * 1.15f;
            const float btnW = std::max(1.0f, avail / 3.0f);
            const bool showText = (btnW >= 68.0f * s);
            bool changed = false;

            ImGui::PushID("TerrainTabs");
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
            ImGui::BeginGroup();
            const ImVec2 origin = ImGui::GetCursorScreenPos();

            for (int i = 0; i < 3; ++i) {
                if (i > 0) ImGui::SameLine(0.0f, 0.0f);
                const bool isSelected = (static_cast<int>(activeTab) == i);
                ImGui::PushID(i);
                if (isSelected) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
                }
                if (ImGui::Button("##tab", ImVec2(btnW, btnH))) {
                    activeTab = isSelected ? ToolTab::None : static_cast<ToolTab>(i);
                    changed = true;
                }
                if (isSelected) ImGui::PopStyleColor(2);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s\n%s", kTabNames[i], kTabTooltips[i]);

                const ImVec2 a = ImGui::GetItemRectMin();
                const ImVec2 b = ImGui::GetItemRectMax();
                auto* draw = ImGui::GetWindowDrawList();
                const ImU32 ink = ImGui::GetColorU32(isSelected ? ImGuiCol_Text : ImGuiCol_TextDisabled);
                const float iconSize = 12.0f * s;
                const ImVec2 textSize = showText ? ImGui::CalcTextSize(kTabNames[i]) : ImVec2(0, 0);
                const float gap = showText ? 5.0f * s : 0.0f;
                const float contentW = iconSize + gap + textSize.x;
                const float startX = a.x + std::max(4.0f * s, (b.x - a.x - contentW) * 0.5f);
                const float cy = (a.y + b.y) * 0.5f;
                const ImVec2 ic(startX + iconSize * 0.5f, cy);
                const float r = iconSize * 0.42f;
                const float thick = 1.4f * s;

                if (i == 0) {
                    // 2x2 tiles grid + plus corner
                    draw->AddRect(ImVec2(ic.x - r, ic.y - r), ImVec2(ic.x - 0.5f * s, ic.y - 0.5f * s), ink, 0.0f, 0, thick);
                    draw->AddRect(ImVec2(ic.x - r, ic.y + 0.5f * s), ImVec2(ic.x - 0.5f * s, ic.y + r), ink, 0.0f, 0, thick);
                    draw->AddRect(ImVec2(ic.x + 0.5f * s, ic.y + 0.5f * s), ImVec2(ic.x + r, ic.y + r), ink, 0.0f, 0, thick);
                    const float px = ic.x + r * 0.55f, py = ic.y - r * 0.55f, pr = r * 0.42f;
                    draw->AddLine(ImVec2(px - pr, py), ImVec2(px + pr, py), ink, thick);
                    draw->AddLine(ImVec2(px, py - pr), ImVec2(px, py + pr), ink, thick);
                } else if (i == 1) {
                    // Paint brush stroke
                    draw->AddLine(ImVec2(ic.x - r * 0.3f, ic.y + r * 0.25f), ImVec2(ic.x + r * 0.85f, ic.y - r * 0.85f), ink, thick * 1.15f);
                    draw->AddCircleFilled(ImVec2(ic.x - r * 0.55f, ic.y + r * 0.55f), r * 0.42f, ink);
                } else {
                    // Settings sliders
                    for (int k = -1; k <= 1; ++k) {
                        const float y = ic.y + k * r * 0.65f;
                        draw->AddLine(ImVec2(ic.x - r, y), ImVec2(ic.x + r, y), ink, thick);
                        draw->AddCircleFilled(ImVec2(ic.x + (k == 0 ? -r * 0.35f : r * 0.35f), y), 1.8f * s, ink);
                    }
                }

                if (showText) {
                    const ImVec2 textPos(startX + iconSize + gap, cy - textSize.y * 0.5f);
                    draw->AddText(textPos, ink, kTabNames[i]);
                }
                if (isSelected) {
                    draw->AddLine(ImVec2(a.x + 1.0f, b.y - 1.5f * s), ImVec2(b.x - 1.0f, b.y - 1.5f * s),
                        ImGui::GetColorU32(ImGuiCol_CheckMark), 2.0f * s);
                }
                ImGui::PopID();
            }

            auto* draw = ImGui::GetWindowDrawList();
            const ImU32 border = ImGui::GetColorU32(ImGuiCol_Border);
            draw->AddRect(origin, ImVec2(origin.x + avail, origin.y + btnH), border, EditorStyle::CornerRadius * s);
            draw->AddLine(ImVec2(origin.x + btnW, origin.y), ImVec2(origin.x + btnW, origin.y + btnH), border);
            draw->AddLine(ImVec2(origin.x + btnW * 2.0f, origin.y), ImVec2(origin.x + btnW * 2.0f, origin.y + btnH), border);

            ImGui::EndGroup();
            ImGui::PopStyleVar(2);
            ImGui::PopID();
            return changed;
        }

        bool BakeLayers(const TerrainSurfaceV2& surface, const std::filesystem::path& path,
            Terrain& t, std::string& error) {
            auto& assets = AssetManager::Get();
            struct Tile { std::array<glm::vec3, 64 * 64> RGB; };
            std::unordered_map<uint64_t, Tile> tiles;
            auto load = [&](AssetHandle handle) {
                if (!uint64_t(handle) || tiles.contains(uint64_t(handle))) return true;
                auto src = assets.GetRegistry().GetFileSystemPath(handle);
                std::ifstream input(src, std::ios::binary | std::ios::ate);
                if (!input || input.tellg() <= 0 || input.tellg() > 256 * 1024 * 1024) {
                    error = "Missing or oversized layer texture";
                    return false;
                }
                std::vector<uint8_t> bytes(static_cast<size_t>(input.tellg())), artifact;
                input.seekg(0);
                TextureArtifactView view;
                if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())
                    || !BuildTextureArtifact(bytes, { { "compression", "RGBA8" }, { "generateMipmaps", "false" } },
                        "editor", artifact, error)
                    || !ParseTextureArtifact(artifact, view, error) || view.Format != TextureArtifactFormat::RGBA8)
                    return false;
                auto& tile = tiles[uint64_t(handle)];
                auto pixels = view.Mips.front().Bytes;
                for (unsigned y = 0; y < 64; ++y)
                for (unsigned x = 0; x < 64; ++x) {
                    unsigned px = (2 * x + 1) * view.Width / 128, py = (127 - 2 * y) * view.Height / 128;
                    size_t i = 4 * (size_t(py) * view.Width + px);
                    tile.RGB[y * 64 + x] = glm::vec3(pixels[i], pixels[i + 1], pixels[i + 2]) / 255.f;
                }
                return true;
            };
            const int activeLayers = surface.EightLayerMode ? 8 : 4;
            for (int i = 0; i < activeLayers; ++i) {
                const auto& l = surface.Layers[i];
                if (!load(l.Albedo) || !load(l.Normal) || !load(l.Roughness)) return false;
            }
            TerrainLayerMaps maps;
            if (!maps.Bake(surface, [&](const TerrainPbrLayerRef& l, int x, int y, glm::vec3& color, glm::vec3& detail) {
                int i = y * 64 + x;
                if (uint64_t(l.Albedo)) color = tiles.at(uint64_t(l.Albedo)).RGB[i];
                if (uint64_t(l.Normal)) {
                    auto n = tiles.at(uint64_t(l.Normal)).RGB[i];
                    detail.x = n.x;
                    detail.y = n.y;
                }
                if (uint64_t(l.Roughness)) detail.z = tiles.at(uint64_t(l.Roughness)).RGB[i].r;
                return true;
            })) { error = "Layer texture bake failed"; return false; }

            std::array<AssetHandle, 4> handles{ AssetHandle(0), AssetHandle(0), AssetHandle(0), AssetHandle(0) };
            for (int i = 0; i < (surface.EightLayerMode ? 4 : 3); ++i) {
                const auto& bytes = maps.Png[i];
                uint64_t hash = 14695981039346656037ULL;
                for (auto byte : bytes) hash = (hash ^ byte) * 1099511628211ULL;
                auto output = path.parent_path() / path.stem();
                output += "." + std::string(TerrainLayerMaps::Names[i]) + "." + std::to_string(hash) + ".png";
                std::error_code ec;
                if (!std::filesystem::exists(output, ec)) {
                    if (ec || !FileSystem::WriteFileAtomically(output,
                        { reinterpret_cast<const char*>(bytes.data()), bytes.size() }, error)) return false;
                } else {
                    std::ifstream prior(output, std::ios::binary);
                    if (!prior || !std::equal(bytes.begin(), bytes.end(), std::istreambuf_iterator<char>(prior),
                        std::istreambuf_iterator<char>(), [](uint8_t a, char b) { return a == uint8_t(b); })) {
                        error = "Generated layer image changed on disk";
                        return false;
                    }
                }
                handles[i] = assets.ImportAsset(output);
                if (!uint64_t(handles[i]) || !assets.SetImportSettings(handles[i], TerrainLayerMaps::Settings(i))) {
                    error = "Layer texture import failed";
                    return false;
                }
            }
            t.LayerColors = handles[0];
            t.LayerNormalsRoughness = handles[1];
            t.Weights0 = handles[2];
            t.Weights1 = handles[3];
            error.clear();
            return true;
        }
    }

    void TerrainSurfaceTool::SyncPendingSettingsFromData() {
        if (!data) return;
        pendingTileSize = data->TileSizeMeters();
        pendingMaxHeight = data->MaxHeightMeters();
        pendingResIndex = CellsToResIndex(data->ChunkCells);
        height = std::min(height, data->MaxHeightMeters());
        if (!data->HasChunk(selectedTile.x, selectedTile.y) && !data->Chunks.empty())
            selectedTile = { data->Chunks.front().ChunkX, data->Chunks.front().ChunkZ };
        layer = std::clamp(layer, 0, static_cast<int>(data->GetActiveLayerCount()) - 1);
    }

    AssetHandle TerrainSurfaceTool::ImportLocalTextureIntoProject(const std::filesystem::path& sourceFile,
        const char* colorSpace, std::string& outError) {
        if (sourceFile.empty() || path.empty()) {
            outError = "No source file or terrain project path.";
            return AssetHandle(0);
        }
        auto texDir = (path.parent_path() / "Textures").lexically_normal();
        std::error_code ec;
        std::filesystem::create_directories(texDir, ec);
        if (ec) {
            outError = "Could not create Terrain/Textures folder: " + ec.message();
            return AssetHandle(0);
        }
        auto dest = texDir / sourceFile.filename();
        if (std::filesystem::weakly_canonical(sourceFile, ec) != std::filesystem::weakly_canonical(dest, ec)) {
            if (std::filesystem::exists(dest, ec)) {
                const auto stem = sourceFile.stem().string();
                const auto ext = sourceFile.extension().string();
                for (int i = 1; i < 1000; ++i) {
                    auto candidate = texDir / (stem + "_" + std::to_string(i) + ext);
                    if (!std::filesystem::exists(candidate, ec)) { dest = candidate; break; }
                }
            }
            std::filesystem::copy_file(sourceFile, dest, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) {
                outError = "Failed to copy texture into project: " + ec.message();
                return AssetHandle(0);
            }
        }
        auto& assets = AssetManager::Get();
        AssetHandle handle = assets.ImportAsset(dest);
        if (!uint64_t(handle)) {
            outError = "AssetManager failed to import copied texture.";
            return AssetHandle(0);
        }
        assets.SetImportSettings(handle, { { "colorSpace", colorSpace } });
        outError.clear();
        return handle;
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

        std::string v2Err;
        if (!data->SaveToDirectory(v2Dir, &v2Err)) {
            error = "Failed to save Terrain V2 directory: " + v2Err;
            return false;
        }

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
        statusMessage = "Saved terrain.";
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

        // Single-Terrain authoring starts with 1 tile at (0, 0) (256 x 256 m, 65 x 65 samples).
        data = std::make_unique<TerrainSurfaceV2>();
        data->InitializeSingleTile(0, 0, 64, 4.0f);
        selectedTile = { 0, 0 };
        activeTab = ToolTab::Tiles;
        chunkLods.assign(data->Chunks.size(), 0u);
        SyncPendingSettingsFromData();
        if (!Write(true)) return {};

        auto entity = scene.CreateEntity("Terrain");
        auto& t = entity.AddComponent<Terrain>();
        t.Data = meshId;
        t.Albedo = textureId;
        t.DynamicLOD = true;
        t.PixelError = 2.0f;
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
        activeTab = ToolTab::Paint;
        SyncPendingSettingsFromData();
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
        roadPreview=false;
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
        SyncPendingSettingsFromData();
        ResetPreview();
    }

    void TerrainSurfaceTool::Sync(Entity selected, bool editable) {
        if (!editable || !selected || !selected.HasComponent<Terrain>() ||
            !selected.ReadComponent<Terrain>().Enabled || !selected.GetScene()->IsVisibleInEditorScene(selected)) {
            End(true);
            if (preview.owner) redraw = true;
            preview.owner = nullptr;
            return;
        }
        if (preview.owner != selected.GetScene() || preview.entity != uint32_t(selected)) {
            End(true);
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
                    chunkLods[0] = 0u;
                data->BuildStitchedLodMesh(chunkLods, vertices, indices);
            } else {
                data->BuildFullCollisionMesh(vertices, indices);
            }
            preview.mesh = Mesh::Create(vertices, indices);
            geometryDirty = false;
        }
        if (textureDirty) {
            if (data->ComputePaintHash() != savedPaintHash || upgradedFromLegacy || changed) {
                auto bytes = data->BuildCompositeAlbedoPng(true);
                preview.albedo = Texture2D::Create(bytes.data(), bytes.size(), "TerrainV2Paint.png");
            } else {
                preview.albedo.reset();
            }
            textureDirty = false;
        }
        return &preview;
    }

    void TerrainSurfaceTool::DrawLayerTextureSlot(const char* label, AssetHandle& handle, const char* colorSpace) {
        ImGui::PushID(label);
        EditorUI::Label(label);
        const float avail = std::max(1.0f, ImGui::CalcItemWidth());
        const float btnH = ImGui::GetFrameHeight();
        const float gap = 2.0f * EditorUI::Scale();
        const bool hasTex = uint64_t(handle) != 0;
        const float clearW = hasTex ? btnH : 0.0f;
        const float refW = std::max(1.0f, avail - btnH - gap - (hasTex ? (clearW + gap) : 0.0f));

        std::string display = "None";
        if (hasTex) {
            const auto* meta = AssetManager::Get().GetRegistry().GetMetadata(handle);
            if (!meta || meta->IsMissing) display = "Missing";
            else display = PathToUTF8(meta->FilePath.filename());
        }

        EditorUI::ReferenceButton((display + "##ref").c_str(), ImVec2(refW, btnH));
        if (ImGui::IsItemHovered() && hasTex) {
            const auto p = AssetManager::Get().GetRegistry().GetFileSystemPath(handle);
            if (!p.empty()) ImGui::SetTooltip("%s", PathToUTF8(p).c_str());
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(AssetDragDropPayloadID)) {
                if (payload->DataSize == sizeof(uint64_t)) {
                    const AssetHandle candidate(*static_cast<const uint64_t*>(payload->Data));
                    const auto* meta = AssetManager::Get().GetRegistry().GetMetadata(candidate);
                    if (meta && meta->Type == AssetType::Texture2D) {
                        handle = candidate;
                        changed = textureDirty = redraw = true;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        ImGui::SameLine(0.0f, gap);
        if (EditorUI::PickerButton("##pick")) {
            const auto chosen = FileDialogs::OpenFile("Image Files (*.png;*.jpg;*.jpeg)\0*.png;*.jpg;*.jpeg\0All Files (*.*)\0*.*\0");
            if (!chosen.empty()) {
                std::string importErr;
                const AssetHandle imported = ImportLocalTextureIntoProject(chosen, colorSpace, importErr);
                if (uint64_t(imported)) {
                    handle = imported;
                    changed = textureDirty = redraw = true;
                    error.clear();
                } else {
                    error = importErr;
                }
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Import local PNG / JPG into project");

        if (hasTex) {
            ImGui::SameLine(0.0f, gap);
            if (EditorUI::ReferenceButton("x##clear", ImVec2(clearW, btnH))) {
                handle = AssetHandle(0);
                changed = textureDirty = redraw = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Clear texture");
        }
        ImGui::PopID();
    }

    void TerrainSurfaceTool::ReloadImportPreview() {
        importPreviewImg = {};
        importError.clear();
        if (importSourcePath.empty()) return;
        TerrainHeightmapIO::DecodeHeightmapFile(importSourcePath, importDecodeOpt, importPreviewImg, importError);
    }

    void TerrainSurfaceTool::DrawHeightmapImportModal() {
        if (openImportModal) {
            ImGui::OpenPopup("Import Heightmap");
            openImportModal = false;
            importApplyOpt.MinHeightMeters = 0.0f;
            importApplyOpt.MaxHeightMeters = data ? data->MaxHeightMeters() : 600.0f;
            importApplyOpt.TargetMinChunkX = importApplyOpt.TargetMaxChunkX = selectedTile.x;
            importApplyOpt.TargetMinChunkZ = importApplyOpt.TargetMaxChunkZ = selectedTile.y;
        }
        ImGui::SetNextWindowSize(ImVec2(420.0f * EditorUI::Scale(), 0.0f), ImGuiCond_Appearing);
        if (!ImGui::BeginPopupModal("Import Heightmap", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            return;

        EditorUI::Label("Source File");
        const float btnH = ImGui::GetFrameHeight();
        const float avail = std::max(1.0f, ImGui::CalcItemWidth());
        const float gap = 4.0f * EditorUI::Scale();
        const float pickW = 72.0f * EditorUI::Scale();
        const std::string fileLabel = importSourcePath.empty() ? "Select PNG / RAW / R16..." : PathToUTF8(importSourcePath.filename());
        EditorUI::ReferenceButton((fileLabel + "##hmfile").c_str(), ImVec2(std::max(1.0f, avail - pickW - gap), btnH));
        ImGui::SameLine(0.0f, gap);
        if (ImGui::Button("Browse...", ImVec2(pickW, btnH))) {
            const auto chosen = FileDialogs::OpenFile("Heightmaps (*.png;*.raw;*.r16)\0*.png;*.raw;*.r16\0All Files (*.*)\0*.*\0");
            if (!chosen.empty()) {
                importSourcePath = chosen;
                importDecodeOpt.RawWidth = importDecodeOpt.RawHeight = 0;
                ReloadImportPreview();
            }
        }

        const auto ext = importSourcePath.extension().string();
        const bool isRaw = (ext == ".raw" || ext == ".RAW" || ext == ".r16" || ext == ".R16");
        if (isRaw) {
            int dims[2] = { static_cast<int>(importDecodeOpt.RawWidth), static_cast<int>(importDecodeOpt.RawHeight) };
            if (EditorUI::InputInt2("RAW Size", dims)) {
                importDecodeOpt.RawWidth = static_cast<uint32_t>(std::max(0, dims[0]));
                importDecodeOpt.RawHeight = static_cast<uint32_t>(std::max(0, dims[1]));
                ReloadImportPreview();
            }
            if (EditorUI::Checkbox("Big Endian", &importDecodeOpt.RawBigEndian))
                ReloadImportPreview();
        } else if (importPreviewImg.Valid() && importPreviewImg.SourceChannels >= 3) {
            constexpr const char* kChannels[] = { "Luminance", "Red", "Green", "Blue" };
            int ch = static_cast<int>(importDecodeOpt.Channel);
            if (EditorUI::Combo("Channel", &ch, kChannels, 4)) {
                importDecodeOpt.Channel = static_cast<TerrainHeightmapChannel>(ch);
                ReloadImportPreview();
            }
        }

        if (importPreviewImg.Valid()) {
            char metaBuf[128];
            std::snprintf(metaBuf, sizeof(metaBuf), "%u x %u · %u-bit · %u ch · range %u..%u",
                importPreviewImg.Width, importPreviewImg.Height, importPreviewImg.SourceBitDepth,
                importPreviewImg.SourceChannels, importPreviewImg.MinValue, importPreviewImg.MaxValue);
            ReadOnlyRow("Source Info", metaBuf);
        }
        if (!importError.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.42f, 0.36f, 1.0f));
            ImGui::TextWrapped("%s", importError.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Separator();
        constexpr const char* kScopes[] = { "Whole Terrain", "Current Tile", "Tile Range" };
        int scope = static_cast<int>(importApplyOpt.Scope);
        if (EditorUI::Combo("Target", &scope, kScopes, 3)) {
            importApplyOpt.Scope = static_cast<TerrainHeightmapScope>(scope);
            if (importApplyOpt.Scope == TerrainHeightmapScope::CurrentTile) {
                importApplyOpt.TargetMinChunkX = importApplyOpt.TargetMaxChunkX = selectedTile.x;
                importApplyOpt.TargetMinChunkZ = importApplyOpt.TargetMaxChunkZ = selectedTile.y;
            }
        }
        if (importApplyOpt.Scope == TerrainHeightmapScope::RectSelection) {
            int mn[2] = { importApplyOpt.TargetMinChunkX, importApplyOpt.TargetMinChunkZ };
            int mx[2] = { importApplyOpt.TargetMaxChunkX, importApplyOpt.TargetMaxChunkZ };
            if (EditorUI::InputInt2("Min Tile", mn)) { importApplyOpt.TargetMinChunkX = mn[0]; importApplyOpt.TargetMinChunkZ = mn[1]; }
            if (EditorUI::InputInt2("Max Tile", mx)) { importApplyOpt.TargetMaxChunkX = mx[0]; importApplyOpt.TargetMaxChunkZ = mx[1]; }
        }
        if (data && (data->IsSparse() || importApplyOpt.Scope == TerrainHeightmapScope::RectSelection))
            EditorUI::Checkbox("Fill Missing Tiles", &importApplyOpt.FillMissingSparseTiles);

        constexpr const char* kFit[] = { "Resample Fit", "Center Crop" };
        int fit = static_cast<int>(importApplyOpt.FitMode);
        if (EditorUI::Combo("Fit Mode", &fit, kFit, 2))
            importApplyOpt.FitMode = static_cast<TerrainHeightmapFitMode>(fit);

        float range[2] = { importApplyOpt.MinHeightMeters, importApplyOpt.MaxHeightMeters };
        if (EditorUI::InputFloat2("Height Range (m)", range, "%.2f")) {
            importApplyOpt.MinHeightMeters = std::clamp(range[0], 0.0f, data ? data->MaxHeightMeters() : 600.0f);
            importApplyOpt.MaxHeightMeters = std::clamp(range[1], importApplyOpt.MinHeightMeters, data ? data->MaxHeightMeters() : 600.0f);
        }
        EditorUI::Checkbox("Invert", &importApplyOpt.Invert);
        EditorUI::Checkbox("Flip Horizontal", &importApplyOpt.FlipX);
        EditorUI::Checkbox("Flip Vertical", &importApplyOpt.FlipY);

        ImGui::Separator();
        ImGui::BeginDisabled(!importPreviewImg.Valid() || !data);
        if (ImGui::Button("Apply")) {
            TerrainHeightmapImportReport report;
            std::string applyErr;
            if (TerrainHeightmapIO::ApplyHeightmapToTerrain(*data, importPreviewImg, importApplyOpt, report, applyErr, true)) {
                changed = geometryDirty = textureDirty = redraw = true;
                SyncPendingSettingsFromData();
                char msg[128];
                std::snprintf(msg, sizeof(msg), "Imported heightmap to %u tile(s) (%u x %u samples).",
                    report.AffectedChunks, report.TargetSamplesX, report.TargetSamplesZ);
                statusMessage = msg;
                error.clear();
                ImGui::CloseCurrentPopup();
            } else {
                importError = applyErr;
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
            ImGui::CloseCurrentPopup();

        ImGui::EndPopup();
    }

    void TerrainSurfaceTool::DrawRemoveLayerModal() {
        if (pendingRemoveLayer < 0 || !data) return;
        if (!ImGui::IsPopupOpen("Remove Terrain Layer"))
            ImGui::OpenPopup("Remove Terrain Layer");
        if (!ImGui::BeginPopupModal("Remove Terrain Layer", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            return;

        const uint32_t count = data->GetActiveLayerCount();
        ImGui::TextWrapped("Reassign existing weights from '%s' to:", data->Layers[pendingRemoveLayer].Name.c_str());
        if (removeLayerFallback == pendingRemoveLayer || removeLayerFallback < 0 || removeLayerFallback >= static_cast<int>(count))
            removeLayerFallback = (pendingRemoveLayer == 0) ? 1 : 0;

        if (EditorUI::BeginCombo("Receiver Layer", data->Layers[removeLayerFallback].Name.c_str())) {
            for (uint32_t i = 0; i < count; ++i) {
                if (static_cast<int>(i) == pendingRemoveLayer) continue;
                const bool sel = (static_cast<int>(i) == removeLayerFallback);
                if (ImGui::Selectable(data->Layers[i].Name.c_str(), sel))
                    removeLayerFallback = static_cast<int>(i);
            }
            ImGui::EndCombo();
        }
        ImGui::Separator();
        if (ImGui::Button("Remove")) {
            if (data->RemoveLayer(static_cast<uint32_t>(pendingRemoveLayer), static_cast<uint32_t>(removeLayerFallback), true)) {
                SyncPendingSettingsFromData();
                changed = textureDirty = redraw = true;
            }
            pendingRemoveLayer = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            pendingRemoveLayer = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    void TerrainSurfaceTool::DrawTilesTab() {
        char coordBuf[64], countBuf[64], spanBuf[96];
        std::snprintf(coordBuf, sizeof(coordBuf), "(%d, %d)", selectedTile.x, selectedTile.y);
        std::snprintf(countBuf, sizeof(countBuf), "%zu%s", data->GetChunkCount(), data->IsSparse() ? " (sparse)" : "");
        std::snprintf(spanBuf, sizeof(spanBuf), "%.0fx%.0f m (%ux%u)",
            data->TotalWidthX(), data->TotalWidthZ(), data->ChunksX, data->ChunksZ);

        ReadOnlyRow("Selected Tile", coordBuf);
        ReadOnlyRow("Tiles", countBuf);
        ReadOnlyRow(data->IsSparse() ? "Bounding Span" : "Total Size", spanBuf);

        EditorUI::Combo("New Tile Mode", &tileInitMode, kInitModeNames, 3);
        if (tileInitMode == static_cast<int>(TerrainTileInitMode::Flat)) {
            EditorUI::InputFloat("Flat Height", &flatTileHeight, 0.0f, 0.0f, "%.2f m");
            flatTileHeight = std::clamp(flatTileHeight, 0.0f, data->MaxHeightMeters());
        }
        WrappedHint("Click any '+' slot in Scene to add an adjacent tile.");

        if (DrawSectionHeader("Batch Expand", false)) {
            const float gap = 4.0f * EditorUI::Scale();
            if (ImGui::Button("3x3")) {
                batchMin[0] = selectedTile.x - 1; batchMin[1] = selectedTile.y - 1;
                batchMax[0] = selectedTile.x + 1; batchMax[1] = selectedTile.y + 1;
            }
            ImGui::SameLine(0.0f, gap);
            if (ImGui::Button("5x5")) {
                batchMin[0] = selectedTile.x - 2; batchMin[1] = selectedTile.y - 2;
                batchMax[0] = selectedTile.x + 2; batchMax[1] = selectedTile.y + 2;
            }
            ImGui::SameLine(0.0f, gap);
            if (ImGui::Button("7x7")) {
                batchMin[0] = selectedTile.x - 3; batchMin[1] = selectedTile.y - 3;
                batchMax[0] = selectedTile.x + 3; batchMax[1] = selectedTile.y + 3;
            }

            EditorUI::InputInt2("Min Tile", batchMin);
            EditorUI::InputInt2("Max Tile", batchMax);
            const auto previewRes = data->PreviewBatchExpand(batchMin[0], batchMin[1], batchMax[0], batchMax[1]);
            char prevBuf[96];
            std::snprintf(prevBuf, sizeof(prevBuf), "+%u new, %u kept (~%s)",
                previewRes.Added, previewRes.Kept, FormatMemoryBytes(previewRes.EstimatedBytes).c_str());
            ReadOnlyRow("Preview", prevBuf);

            ImGui::BeginDisabled(previewRes.Added == 0 || data->GetChunkCount() + previewRes.Added > TerrainSurfaceV2::MaxChunks);
            if (ImGui::Button("Apply Batch Expand")) {
                const auto res = data->BatchExpand(batchMin[0], batchMin[1], batchMax[0], batchMax[1],
                    static_cast<TerrainTileInitMode>(tileInitMode), flatTileHeight, true);
                if (res.Added > 0) {
                    changed = geometryDirty = textureDirty = redraw = true;
                    SyncPendingSettingsFromData();
                    char msg[96];
                    std::snprintf(msg, sizeof(msg), "Added %u tile(s), kept %u.", res.Added, res.Kept);
                    statusMessage = msg;
                }
            }
            ImGui::EndDisabled();
        }

        if (DrawSectionHeader("Tile Actions", false)) {
            if (ImGui::Button("Import Heightmap...")) {
                importApplyOpt.Scope = TerrainHeightmapScope::CurrentTile;
                openImportModal = true;
            }
            ImGui::SameLine();
            const bool canRemove = data->GetChunkCount() > 1 && data->HasChunk(selectedTile.x, selectedTile.y);
            ImGui::BeginDisabled(!canRemove);
            if (ImGui::Button("Remove Tile")) {
                std::string reason;
                if (data->RemoveChunk(selectedTile.x, selectedTile.y, &reason, true)) {
                    SyncPendingSettingsFromData();
                    changed = geometryDirty = textureDirty = redraw = true;
                    statusMessage = "Removed tile.";
                } else {
                    error = reason;
                }
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !canRemove)
                ImGui::SetTooltip("Cannot remove the last remaining terrain tile.");
        }
    }

    void TerrainSurfaceTool::DrawPaintTab() {
        const int curIdx = static_cast<int>(paintTool);
        if (EditorUI::BeginCombo("Brush Tool", kPaintToolNames[curIdx])) {
            for (int i = 0; i < static_cast<int>(std::size(kPaintToolNames)); ++i) {
                const bool sel = (i == curIdx);
                if (ImGui::Selectable(kPaintToolNames[i], sel)) {
                    End();
                    paintTool = static_cast<PaintTool>(i);
                }
                if (sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        // Context-specific tool parameters
        if (paintTool == PaintTool::RaiseLower) {
            WrappedHint("Drag to raise. Hold Shift to lower.");
        } else if (paintTool == PaintTool::SetHeight) {
            EditorUI::InputFloat("Height", &height, 0.0f, 0.0f, "%.2f m");
            height = std::isfinite(height) ? std::clamp(height, 0.0f, data->MaxHeightMeters()) : 0.0f;
            WrappedHint("Shift + click in Scene picks terrain height.");
            if (ImGui::Button("Flatten All")) {
                data->BeginStroke();
                data->FlattenAll(height);
                data->EndStroke(false);
                changed = geometryDirty = redraw = true;
            }
        } else if (paintTool == PaintTool::Smooth) {
            WrappedHint("Drag to smooth sharp ridges and slopes.");
        } else if (paintTool == PaintTool::PaintHoles) {
            WrappedHint("Drag to dig holes. Hold Shift to fill holes.");
        } else if (paintTool == PaintTool::Stamp) {
            EditorUI::Label("Stamp Map");
            const float btnH = ImGui::GetFrameHeight();
            const float avail = std::max(1.0f, ImGui::CalcItemWidth());
            const float gap = 2.0f * EditorUI::Scale();
            const std::string stampName = stampSourcePath.empty() ? "None (pick PNG/RAW)" : PathToUTF8(stampSourcePath.filename());
            EditorUI::ReferenceButton((stampName + "##stamp").c_str(), ImVec2(std::max(1.0f, avail - btnH - gap), btnH));
            ImGui::SameLine(0.0f, gap);
            if (EditorUI::PickerButton("##pickStamp")) {
                const auto chosen = FileDialogs::OpenFile("Grayscale Stamps (*.png;*.raw;*.r16)\0*.png;*.raw;*.r16\0All Files (*.*)\0*.*\0");
                if (!chosen.empty()) {
                    std::string err;
                    uint32_t sw = 0, sh = 0;
                    std::vector<float> samples;
                    if (TerrainHeightmapIO::DecodeGrayscaleMaskFile(chosen, TerrainHeightmapChannel::Luminance, false, false, sw, sh, samples, err)) {
                        stampSourcePath = chosen;
                        stampWidth = sw;
                        stampHeight = sh;
                        stampSamples = std::move(samples);
                        error.clear();
                    } else {
                        error = err;
                    }
                }
            }
            EditorUI::DragFloat("Stamp Height", &stampHeightMeters, 0.5f, 1.0f, data->MaxHeightMeters(), "%.1f m");
            EditorUI::SliderFloat("Rotation", &stampRotationDeg, 0.0f, 360.0f, "%.0f deg");
        } else if (paintTool == PaintTool::Road) {
            WrappedHint("Drag between endpoints. Release to apply or Esc to cancel.");
        }

        // Keep the controls used during a stroke above the optional material editor.
        if (DrawSectionHeader("Brush", true)) {
            const bool road = paintTool == PaintTool::Road;
            ImGui::TextDisabled("[ ] radius in Scene");
            if (ImGui::SmallButton("Detail")) { radius=std::max(data->Spacing,3.f); strength=.25f; falloff=.35f; }
            ImGui::SameLine();
            if (ImGui::SmallButton("Broad")) { radius=std::max(data->Spacing,40.f); strength=.4f; falloff=.75f; }
            ImGui::SameLine();
            if (ImGui::SmallButton("Hard edge")) { radius=std::max(data->Spacing,12.f); strength=1.f; falloff=.05f; }
            EditorUI::SliderFloat(road ? "Half Width" : "Radius", &radius, data->Spacing, 160.0f, "%.1f m");
            if (paintTool != PaintTool::PaintHoles)
                EditorUI::SliderFloat("Strength", &strength, 0.01f, 1.0f, "%.2f");
            if (road) {
                EditorUI::DragFloat("Max Cut/Fill", &roadCutFill, 0.1f, 0.f, data->MaxHeightMeters(),
                    "%.2f m", ImGuiSliderFlags_AlwaysClamp);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Limit height change per stroke. Zero allows unrestricted grading.");
            }
            if (paintTool != PaintTool::Stamp && paintTool != PaintTool::PaintHoles)
                EditorUI::SliderFloat("Falloff", &falloff, 0.05f, 0.95f, "%.2f");
        }

        if (paintTool == PaintTool::PaintTexture || paintTool == PaintTool::Road) {
            const uint32_t activeCount = data->GetActiveLayerCount();
            char layersHeader[48];
            std::snprintf(layersHeader, sizeof(layersHeader), "Layers  (%u / %u)###TerrainLayers", activeCount, TerrainSurfaceV2::MaxLayers);
            if (DrawSectionHeader(layersHeader, true)) {
                layer = std::clamp(layer, 0, static_cast<int>(activeCount) - 1);
                const float s = EditorUI::Scale();
                const float avail = std::max(1.0f, ImGui::GetContentRegionAvail().x);
                const float chipH = ImGui::GetFrameHeight();
                const float gap = 4.0f * s;
                const int cols = std::clamp(static_cast<int>((avail + gap) / (100.f*s + gap)), 1, 4);
                const float chipW = std::floor((avail - gap * (cols - 1)) / cols);

                for (uint32_t i = 0; i < activeCount; ++i) {
                    if (i % cols != 0) ImGui::SameLine(0.0f, gap);
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable("##layer", static_cast<int>(i) == layer, 0, ImVec2(chipW, chipH)))
                        layer = static_cast<int>(i);
                    const bool sel = static_cast<int>(i) == layer;
                    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                    auto* draw = ImGui::GetWindowDrawList();
                    const auto& col = data->Layers[i].DefaultAlbedo;
                    const float pad = 4.0f * s;
                    const float sw = chipH - pad * 2.0f;
                    draw->AddRectFilled(ImVec2(a.x + pad, a.y + pad), ImVec2(a.x + pad + sw, a.y + pad + sw),
                        IM_COL32(int(col.r * 255), int(col.g * 255), int(col.b * 255), 255), 2.0f * s);
                    const ImVec2 textMin(a.x + pad + sw + 4.0f * s, a.y + (chipH - ImGui::GetTextLineHeight()) * 0.5f);
                    const ImVec2 textMax(b.x - pad, b.y);
                    const char* txt = data->Layers[i].Name.c_str();
                    ImGui::RenderTextEllipsis(draw, textMin, textMax, textMax.x, textMax.x, txt, nullptr, nullptr);
                    if (ImGui::IsItemHovered() && ImGui::CalcTextSize(txt).x > textMax.x - textMin.x)
                        ImGui::SetTooltip("%s", txt);
                    if (sel)
                        draw->AddLine(a, ImVec2(a.x, b.y), ImGui::GetColorU32(ImGuiCol_CheckMark), 2.f*s);
                    ImGui::PopID();
                }

                const auto listAction = EditorUI::ListFooter("LayerListFooter",
                    activeCount < TerrainSurfaceV2::MaxLayers,
                    activeCount > 1,
                    "Add texture layer (auto-enables 8-layer PBR above 4)",
                    "Remove selected texture layer");
                if (listAction == EditorUI::ListAction::Add) {
                    TerrainPbrLayerRef next;
                    next.Name = "Layer " + std::to_string(activeCount + 1);
                    const int32_t addedIdx = data->AddLayer(next, true);
                    if (addedIdx >= 0) {
                        layer = addedIdx;
                        changed = textureDirty = redraw = true;
                    }
                } else if (listAction == EditorUI::ListAction::Remove && activeCount > 1) {
                    pendingRemoveLayer = layer;
                    removeLayerFallback = (layer == 0) ? 1 : 0;
                }

            }

            layer = std::clamp(layer, 0, static_cast<int>(data->GetActiveLayerCount()) - 1);
            if (DrawSectionHeader("Layer Properties", false)) {
                ImGui::PushID(layer);
                auto& activeLayer = data->Layers[static_cast<size_t>(layer)];
                std::array<char, 64> nameBuf{};
                std::snprintf(nameBuf.data(), nameBuf.size(), "%s", activeLayer.Name.c_str());
                if (EditorUI::InputText("Name", nameBuf.data(), nameBuf.size())) {
                    activeLayer.Name = nameBuf.data();
                    changed = true;
                }
                DrawLayerTextureSlot("Albedo", activeLayer.Albedo, "sRGB");
                DrawLayerTextureSlot("Normal", activeLayer.Normal, "Linear");
                if (EditorUI::SliderFloat("Roughness", &activeLayer.DefaultRoughness, 0.04f, 1.0f, "%.2f"))
                    changed = true;
                DrawLayerTextureSlot("Roughness Map", activeLayer.Roughness, "Linear");
                if (EditorUI::DragFloat("Tiling", &activeLayer.TilingScale, 0.25f, 0.5f, 128.0f, "%.1f m", ImGuiSliderFlags_AlwaysClamp))
                    changed = true;
                if (EditorUI::Color3("Tint", &activeLayer.DefaultAlbedo.x))
                    changed = textureDirty = redraw = true;
                if (ImGui::Button("Import Weight Mask...")) {
                    const auto chosen = FileDialogs::OpenFile("Grayscale Mask (*.png;*.jpg)\0*.png;*.jpg\0All Files (*.*)\0*.*\0");
                    if (!chosen.empty()) {
                        uint32_t mw = 0, mh = 0;
                        std::vector<float> mask;
                        std::string err;
                        if (TerrainHeightmapIO::DecodeGrayscaleMaskFile(chosen, TerrainHeightmapChannel::Luminance, false, false, mw, mh, mask, err)) {
                            if (data->ApplyWeightMask(static_cast<uint32_t>(layer), mask, mw, mh,
                                data->MinChunkX, data->MinChunkZ, data->MaxChunkX, data->MaxChunkZ, true)) {
                                changed = textureDirty = redraw = true;
                                statusMessage = "Applied grayscale weight mask.";
                                error.clear();
                            }
                        } else {
                            error = err;
                        }
                    }
                }
                ImGui::PopID();
            }
        }
    }

    void TerrainSurfaceTool::DrawSettingsTab(Entity e, bool& modified) {
        auto& t = e.GetComponent<Terrain>();

        if (DrawSectionHeader("Size & Precision", true)) {
            EditorUI::InputFloat("Tile Size", &pendingTileSize, 0.0f, 0.0f, "%.0f m");
            pendingTileSize = std::clamp(pendingTileSize, 16.0f, 4096.0f);
            EditorUI::InputFloat("Max Height", &pendingMaxHeight, 0.0f, 0.0f, "%.2f m");
            pendingMaxHeight = std::clamp(pendingMaxHeight, 1.0f, 655.35f);
            EditorUI::Combo("Resolution", &pendingResIndex, kResLabels, 4);

            const uint32_t pendingCells = kResCells[std::clamp(pendingResIndex, 0, 3)];
            char spacingBuf[64];
            std::snprintf(spacingBuf, sizeof(spacingBuf), "%.2f m", pendingTileSize / static_cast<float>(pendingCells));
            ReadOnlyRow("Sample Spacing", spacingBuf);

            const bool sizeOrResDirty = (pendingCells != data->ChunkCells)
                || (std::abs(pendingTileSize - data->TileSizeMeters()) > 0.05f);
            const bool maxHeightDirty = std::abs(pendingMaxHeight - data->MaxHeightMeters()) > 0.005f;
            if (maxHeightDirty && pendingMaxHeight < data->MaxHeightMeters())
                EditorUI::Checkbox("Remap Heights", &proportionalHeightRemap);

            if (sizeOrResDirty || maxHeightDirty) {
                if (ImGui::Button("Apply Size / Precision")) {
                    bool ok = true;
                    if (sizeOrResDirty) {
                        ok = data->ResizeResolution(pendingCells, pendingTileSize, true);
                        if (!ok) error = "Could not resample terrain resolution.";
                    }
                    if (ok && maxHeightDirty) {
                        if (!data->RemapHeightLimitMeters(pendingMaxHeight, proportionalHeightRemap, true)) {
                            error = "Max height is below existing terrain peaks. Enable 'Remap Heights' to scale.";
                            ok = false;
                        }
                    }
                    if (ok) {
                        SyncPendingSettingsFromData();
                        changed = geometryDirty = textureDirty = redraw = true;
                        error.clear();
                        statusMessage = "Updated terrain size & precision.";
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Revert"))
                    SyncPendingSettingsFromData();
            }
        }

        if (DrawSectionHeader("Rendering", false)) {
            modified |= EditorUI::Checkbox("Dynamic LOD", &t.DynamicLOD);
            if (t.DynamicLOD)
                modified |= EditorUI::SliderFloat("Pixel Error", &t.PixelError, 0.5f, 16.0f, "%.1f px");
            modified |= EditorUI::Checkbox("Cast Shadows", &t.CastShadows);
            modified |= EditorUI::Checkbox("Receive Shadows", &t.ReceiveShadows);

            if (ImGui::Button("Save & Bake GPU Layers") && Save())
                modified |= BakeLayers(*data, path, t, error);
            if (uint64_t(t.LayerColors)) {
                ImGui::TextDisabled("%d GPU layers active.", uint64_t(t.Weights1) ? 8 : 4);
                if (ImGui::Button("Use Composite Albedo")) {
                    t.LayerColors = t.LayerNormalsRoughness = t.Weights0 = t.Weights1 = AssetHandle(0);
                    modified = true;
                }
            }
            if (EditorUI::Checkbox("Preview LOD", &previewChunkLod))
                geometryDirty = redraw = true;
            if (previewChunkLod) {
                if (EditorUI::SliderInt("Preview Level", &previewForcedLod, 0, int(TerrainSurfaceV2::MaxLodLevel)))
                    geometryDirty = redraw = true;
            }
        }

        if (DrawSectionHeader("Heightmap & Export", false)) {
            if (ImGui::Button("Import Heightmap...")) {
                importApplyOpt.Scope = TerrainHeightmapScope::WholeTerrain;
                openImportModal = true;
            }
            if (ImGui::Button("Export 16-bit PNG...")) {
                const auto dst = FileDialogs::SaveFile("16-bit PNG (*.png)\0*.png\0");
                if (!dst.empty()) {
                    std::vector<uint8_t> png;
                    std::string err;
                    if (TerrainHeightmapIO::ExportTerrainHeightmapPng16(*data, 0.0f, data->MaxHeightMeters(), png, err)
                        && FileSystem::WriteFileAtomically(dst, { reinterpret_cast<const char*>(png.data()), png.size() }, err)) {
                        statusMessage = "Exported 16-bit PNG heightmap.";
                        error.clear();
                    } else {
                        error = err;
                    }
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Export R16...")) {
                const auto dst = FileDialogs::SaveFile("RAW 16-bit (*.r16;*.raw)\0*.r16;*.raw\0");
                if (!dst.empty()) {
                    std::vector<uint8_t> raw;
                    uint32_t w = 0, h = 0;
                    std::string err;
                    if (TerrainHeightmapIO::ExportTerrainHeightmapR16(*data, 0.0f, data->MaxHeightMeters(), false, raw, w, h, err)
                        && FileSystem::WriteFileAtomically(dst, { reinterpret_cast<const char*>(raw.data()), raw.size() }, err)) {
                        statusMessage = "Exported R16 heightmap.";
                        error.clear();
                    } else {
                        error = err;
                    }
                }
            }
        }

        if (DrawSectionHeader("Diagnostics", false)) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%zu (%u x %u%s)", data->GetChunkCount(), data->ChunksX, data->ChunksZ,
                data->IsSparse() ? ", sparse" : "");
            ReadOnlyRow("Tiles", buf);
            std::snprintf(buf, sizeof(buf), "%u x %u", data->TotalSamplesX(), data->TotalSamplesZ());
            ReadOnlyRow("Samples", buf);
            std::snprintf(buf, sizeof(buf), "%u cells", data->CountHoleCells());
            ReadOnlyRow("Holes", buf);
            std::snprintf(buf, sizeof(buf), "%u / %u (%s)", data->GetActiveLayerCount(), TerrainSurfaceV2::MaxLayers,
                data->EightLayerMode ? "8-layer" : "4-layer");
            ReadOnlyRow("PBR Layers", buf);
            ReadOnlyRow("Memory", FormatMemoryBytes(data->EstimateTotalMemoryBytes()).c_str());
            std::snprintf(buf, sizeof(buf), "v%u", data->ManifestVersion);
            ReadOnlyRow("Manifest", buf);
        }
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

        // Top Terrain Data reference field (read-only author data handle)
        const std::string dataLabel = v2Dir.empty() ? "None" : PathToUTF8(v2Dir.stem());
        ReadOnlyRow("Terrain Data", dataLabel.c_str());
        if (ImGui::IsItemHovered() && !v2Dir.empty())
            ImGui::SetTooltip("%s", PathToUTF8(v2Dir).c_str());

        if (upgradedFromLegacy)
            ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.30f, 1.0f), "Upgraded from TCS1. Save to persist .tcterrain2.");

        if (DrawSegmentedTabBar(activeTab))
            End();

        ImGui::Spacing();
        bool modified = false;
        if (activeTab == ToolTab::Tiles)
            DrawTilesTab();
        else if (activeTab == ToolTab::Paint)
            DrawPaintTab();
        else if (activeTab == ToolTab::Settings)
            DrawSettingsTab(e, modified);
        else
            ImGui::TextDisabled("Choose Tiles, Paint, or Settings above.");

        const bool canUndo = data->GetUndoDepth() > 0;
        const bool canRedo = data->GetRedoDepth() > 0;
        if (changed || upgradedFromLegacy || canUndo || canRedo) {
            ImGui::Separator();
            ImGui::BeginDisabled(!canUndo);
            if (DocumentCommands::Button("Undo",DocumentCommands::Action::Undo)) History(false);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!canRedo);
            if (DocumentCommands::Button("Redo",DocumentCommands::Action::Redo)) History(true);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!changed && !upgradedFromLegacy);
            if (DocumentCommands::Button("Save")) Save();
            ImGui::EndDisabled();
            if (changed || !error.empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Reload")) ImGui::OpenPopup("Discard terrain edits?");
            }
        }

        if (!error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.42f, 0.36f, 1.0f));
            ImGui::TextWrapped("%s", error.c_str());
            ImGui::PopStyleColor();
        } else if (changed) {
            WrappedHint("Unsaved terrain changes");
        } else if (!statusMessage.empty()) {
            WrappedHint(statusMessage.c_str());
        }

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

        DrawHeightmapImportModal();
        DrawRemoveLayerModal();
        return modified;
    }

    void TerrainSurfaceTool::DrawTileExpansionOverlay(const EditorViewportHandles& view, bool hover) {
        auto& io = ImGui::GetIO();
        const bool canInteract = hover && !io.KeyAlt && !io.MouseDown[1] && !io.MouseDown[2]
            && std::abs(glm::determinant(preview.world)) >= 1e-8f;
        const auto slots = data->GetExpandableSlots();
        const float tileSize = data->TileSizeMeters();
        auto* draw = ImGui::GetWindowDrawList();
        const float s = EditorUI::Scale();
        const float hitRadius = 15.0f * s;

        hasHoveredEmptySlot = false;
        int bestHoverIdx = -1;
        float bestDist = hitRadius;
        std::vector<glm::vec2> slotCenters(slots.size());
        std::vector<bool> slotVisible(slots.size(), false);

        for (size_t i = 0; i < slots.size(); ++i) {
            const int32_t cx = slots[i].x;
            const int32_t cz = slots[i].y;
            // Anchor empty tile preview at average height of adjacent existing edge.
            float yRef = 0.0f;
            int yCnt = 0;
            const int32_t cells = static_cast<int32_t>(data->ChunkCells);
            const int32_t bx = cx * cells;
            const int32_t bz = cz * cells;
            const int32_t probe[4][2] = { { bx, bz }, { bx + cells, bz }, { bx, bz + cells }, { bx + cells, bz + cells } };
            for (const auto& pr : probe) {
                if (data->HasSample(pr[0], pr[1])) { yRef += data->GetHeightMeters(pr[0], pr[1]); ++yCnt; }
            }
            if (yCnt > 0) yRef /= static_cast<float>(yCnt);

            const glm::vec3 cornersLocal[4] = {
                data->LocalOrigin + glm::vec3(cx * tileSize, yRef, cz * tileSize),
                data->LocalOrigin + glm::vec3((cx + 1) * tileSize, yRef, cz * tileSize),
                data->LocalOrigin + glm::vec3((cx + 1) * tileSize, yRef, (cz + 1) * tileSize),
                data->LocalOrigin + glm::vec3(cx * tileSize, yRef, (cz + 1) * tileSize)
            };
            glm::vec2 screen[4]{};
            bool ok = true;
            for (int k = 0; k < 4; ++k)
                ok &= view.WorldToScreen(glm::vec3(preview.world * glm::vec4(cornersLocal[k], 1.0f)), screen[k]);
            if (!ok) continue;

            const glm::vec3 centerLocal = data->LocalOrigin + glm::vec3((cx + 0.5f) * tileSize, yRef, (cz + 0.5f) * tileSize);
            if (!view.WorldToScreen(glm::vec3(preview.world * glm::vec4(centerLocal, 1.0f)), slotCenters[i]))
                continue;
            slotVisible[i] = true;

            if (canInteract) {
                const float d = glm::length(glm::vec2(io.MousePos.x, io.MousePos.y) - slotCenters[i]);
                if (d < bestDist) { bestDist = d; bestHoverIdx = static_cast<int>(i); }
            }
        }

        if (bestHoverIdx >= 0) {
            hasHoveredEmptySlot = true;
            hoveredEmptySlot = slots[static_cast<size_t>(bestHoverIdx)];
        }

        for (size_t i = 0; i < slots.size(); ++i) {
            if (!slotVisible[i]) continue;
            const bool isHovered = (static_cast<int>(i) == bestHoverIdx);
            const int32_t cx = slots[i].x;
            const int32_t cz = slots[i].y;

            float yRef = 0.0f;
            int yCnt = 0;
            const int32_t cells = static_cast<int32_t>(data->ChunkCells);
            const int32_t bx = cx * cells;
            const int32_t bz = cz * cells;
            const int32_t probe[4][2] = { { bx, bz }, { bx + cells, bz }, { bx, bz + cells }, { bx + cells, bz + cells } };
            for (const auto& pr : probe) {
                if (data->HasSample(pr[0], pr[1])) { yRef += data->GetHeightMeters(pr[0], pr[1]); ++yCnt; }
            }
            if (yCnt > 0) yRef /= static_cast<float>(yCnt);

            const glm::vec3 cornersLocal[4] = {
                data->LocalOrigin + glm::vec3(cx * tileSize, yRef, cz * tileSize),
                data->LocalOrigin + glm::vec3((cx + 1) * tileSize, yRef, cz * tileSize),
                data->LocalOrigin + glm::vec3((cx + 1) * tileSize, yRef, (cz + 1) * tileSize),
                data->LocalOrigin + glm::vec3(cx * tileSize, yRef, (cz + 1) * tileSize)
            };
            glm::vec2 sc[4]{};
            for (int k = 0; k < 4; ++k)
                view.WorldToScreen(glm::vec3(preview.world * glm::vec4(cornersLocal[k], 1.0f)), sc[k]);

            const ImU32 edgeCol = isHovered ? IM_COL32(117, 183, 233, 240) : IM_COL32(210, 224, 238, 120);
            const ImU32 fillCol = isHovered ? IM_COL32(48, 79, 107, 180) : IM_COL32(38, 42, 48, 160);
            for (int k = 0; k < 4; ++k) {
                const auto& p0 = sc[k];
                const auto& p1 = sc[(k + 1) & 3];
                draw->AddLine({ p0.x, p0.y }, { p1.x, p1.y }, edgeCol, isHovered ? 2.0f : 1.2f);
            }

            const ImVec2 c(slotCenters[i].x, slotCenters[i].y);
            const float r = 11.0f * s;
            draw->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), fillCol, EditorStyle::CornerRadius * s);
            draw->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), edgeCol, EditorStyle::CornerRadius * s, 0, 1.3f * s);
            const float pr = 5.0f * s;
            draw->AddLine(ImVec2(c.x - pr, c.y), ImVec2(c.x + pr, c.y), IM_COL32(235, 240, 246, 255), 1.8f * s);
            draw->AddLine(ImVec2(c.x, c.y - pr), ImVec2(c.x, c.y + pr), IM_COL32(235, 240, 246, 255), 1.8f * s);
        }

        if (hasHoveredEmptySlot) {
            ImGui::BeginTooltip();
            ImGui::Text("Add Tile (%d, %d)", hoveredEmptySlot.x, hoveredEmptySlot.y);
            ImGui::TextDisabled("%.0f x %.0f m · %s", tileSize, tileSize, kInitModeNames[std::clamp(tileInitMode, 0, 2)]);
            ImGui::EndTooltip();

            if (ImGui::IsMouseClicked(0)) {
                if (data->AddChunk(hoveredEmptySlot.x, hoveredEmptySlot.y,
                    static_cast<TerrainTileInitMode>(tileInitMode), flatTileHeight, true, true)) {
                    selectedTile = hoveredEmptySlot;
                    changed = geometryDirty = textureDirty = redraw = true;
                    SyncPendingSettingsFromData();
                    if (tileInitMode == static_cast<int>(TerrainTileInitMode::Heightmap)) {
                        importApplyOpt.Scope = TerrainHeightmapScope::CurrentTile;
                        openImportModal = true;
                    }
                }
            }
        } else if (canInteract && ImGui::IsMouseClicked(0)) {
            glm::vec3 o, d;
            if (view.ScreenToWorldRay({ io.MousePos.x, io.MousePos.y }, o, d)) {
                const glm::mat4 inv = glm::inverse(preview.world);
                const auto hit = data->Raycast(glm::vec3(inv * glm::vec4(o, 1.0f)),
                    glm::vec3(inv * glm::vec4(d, 0.0f)), 1e6f, true);
                if (hit.Hit)
                    selectedTile = { hit.ChunkX, hit.ChunkZ };
            }
        }
    }

    void TerrainSurfaceTool::Canvas(const EditorViewportHandles& view, bool hover) {
        if (!preview.owner || !data) return;
        auto* draw = ImGui::GetWindowDrawList();
        const int32_t cells = static_cast<int32_t>(data->ChunkCells);

        auto drawSegment = [&](int32_t x, int32_t z, int32_t dx, int32_t dz, int32_t count, ImU32 col, float thickness) {
            glm::vec2 prev{}, p{};
            bool valid = false;
            const int32_t step = std::max<int32_t>(1, count / 32);
            for (int32_t i = 0; i <= count; i += step) {
                const int32_t gx = x + dx * i;
                const int32_t gz = z + dz * i;
                const glm::vec3 lp = data->LocalOrigin + glm::vec3(gx * data->Spacing, data->GetHeightMeters(gx, gz), gz * data->Spacing);
                const bool ok = view.WorldToScreen(glm::vec3(preview.world * glm::vec4(lp, 1.0f)), p);
                if (ok && valid) draw->AddLine({ prev.x, prev.y }, { p.x, p.y }, col, thickness);
                prev = p;
                valid = ok;
            }
        };

        const ImU32 outerCol = IM_COL32(255, 116, 28, 220);
        const ImU32 seamCol = IM_COL32(88, 196, 240, 120);
        const ImU32 selCol = IM_COL32(255, 166, 48, 255);

        for (const auto& c : data->Chunks) {
            const int32_t bx = c.ChunkX * cells;
            const int32_t bz = c.ChunkZ * cells;
            const bool isSel = (activeTab == ToolTab::Tiles && c.ChunkX == selectedTile.x && c.ChunkZ == selectedTile.y);
            const auto drawEdge = [&](int32_t ex, int32_t ez, int32_t dx, int32_t dz, bool hasNeighbor) {
                if (isSel)
                    drawSegment(ex, ez, dx, dz, cells, selCol, 2.5f);
                else if (!hasNeighbor)
                    drawSegment(ex, ez, dx, dz, cells, outerCol, 1.8f);
                else
                    drawSegment(ex, ez, dx, dz, cells, seamCol, 1.1f);
            };
            drawEdge(bx, bz, 1, 0, data->HasChunk(c.ChunkX, c.ChunkZ - 1));
            drawEdge(bx, bz + cells, 1, 0, data->HasChunk(c.ChunkX, c.ChunkZ + 1));
            drawEdge(bx, bz, 0, 1, data->HasChunk(c.ChunkX - 1, c.ChunkZ));
            drawEdge(bx + cells, bz, 0, 1, data->HasChunk(c.ChunkX + 1, c.ChunkZ));
        }

        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            End(true);
            return;
        }
        if (activeTab == ToolTab::Tiles) {
            DrawTileExpansionOverlay(view, hover);
            return;
        }
        if (activeTab != ToolTab::Paint) {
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
        const bool ignoreHoles = (paintTool == PaintTool::PaintHoles && io.KeyShift);
        const TerrainRaycastHit hit = data->Raycast(localO, localD, 1e6f, ignoreHoles);
        if (!hit.Hit) {
            connected = false;
            return;
        }
        const glm::vec2 center{ hit.Point.x - data->LocalOrigin.x, hit.Point.z - data->LocalOrigin.z };
        if (!io.WantTextInput && !io.KeyCtrl && !io.KeySuper && !io.MouseDown[0] &&
            !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        {
            const int step=int(ImGui::IsKeyPressed(ImGuiKey_RightBracket))-int(ImGui::IsKeyPressed(ImGuiKey_LeftBracket));
            if (step) radius=std::clamp(radius*(step>0 ? 1.15f : 1.f/1.15f),std::min(data->Spacing,160.f),160.f);
        }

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

        if (paintTool==PaintTool::Road) {
            const glm::vec3 end=hit.Point-data->LocalOrigin;
            if (ImGui::IsMouseClicked(0)) { roadStart=end; roadPreview=true; }
            if (!roadPreview) return;
            const glm::vec3 delta=end-roadStart;
            const float span=glm::length(glm::vec2(delta.x,delta.z));
            if (span>0.001f) {
                const glm::vec3 edge=glm::vec3(-delta.z,0,delta.x)*(radius/span);
                for (float side : {-1.f,0.f,1.f}) {
                    const glm::vec3 offset=data->LocalOrigin+side*edge+glm::vec3(0,0.12f,0);
                    glm::vec2 a,b;
                    if (view.WorldToScreen(glm::vec3(preview.world*glm::vec4(roadStart+offset,1)),a)
                        && view.WorldToScreen(glm::vec3(preview.world*glm::vec4(end+offset,1)),b))
                        draw->AddLine({a.x,a.y},{b.x,b.y},ImGui::GetColorU32(ImGuiCol_CheckMark),2*EditorUI::Scale());
                }
                ImGui::SetTooltip("%.1f m  |  target grade %+.1f%%",span,100.f*delta.y/span);
                if (ImGui::IsMouseReleased(0) && GradeTerrainRoad(*data,roadStart,end,radius,strength,falloff,
                    static_cast<uint32_t>(std::clamp(layer,0,int(data->GetActiveLayerCount())-1)),roadCutFill)) {
                    changed=true;
                    ResetPreview();
                }
            }
            return;
        }

        if (ImGui::IsMouseClicked(0)) {
            if (paintTool == PaintTool::SetHeight && io.KeyShift) {
                height = std::clamp(hit.Point.y - data->LocalOrigin.y, 0.0f, data->MaxHeightMeters());
                return;
            }
            selectedTile = { hit.ChunkX, hit.ChunkZ };
            data->BeginStroke();
            strokeActive = true;
            connected = false;
        }
        if (!strokeActive) return;

        const double now = ImGui::GetTime();
        if (connected && glm::length(mouse - lastMouse) < 1.0f &&
            (!ImGui::IsMouseDown(0) || now - lastTime < 0.1 || paintTool == PaintTool::SetHeight || paintTool == PaintTool::Stamp))
            return;

        const int steps = connected ? std::max(1, int(std::ceil(glm::length(center - last) / (radius * 0.35f)))) : 1;
        for (int i = 1; i <= steps; ++i) {
            const glm::vec2 c = glm::mix(last, center, float(i) / float(steps));
            bool stamped = false;
            if (paintTool == PaintTool::Stamp) {
                if (!stampSamples.empty() && stampWidth > 0 && stampHeight > 0) {
                    stamped = data->StampHeightmapBrush(c, radius, strength, glm::radians(stampRotationDeg),
                        stampHeightMeters, stampSamples, stampWidth, stampHeight, io.KeyShift);
                }
            } else {
                BrushKind legacyBrush = BrushKind::RaiseLower;
                switch (paintTool) {
                    case PaintTool::RaiseLower:   legacyBrush = BrushKind::RaiseLower; break;
                    case PaintTool::SetHeight:    legacyBrush = BrushKind::SetHeight; break;
                    case PaintTool::Smooth:       legacyBrush = BrushKind::Smooth; break;
                    case PaintTool::PaintTexture: legacyBrush = BrushKind::Paint; break;
                    case PaintTool::PaintHoles:   legacyBrush = BrushKind::Holes; break;
                    default: break;
                }
                stamped = data->StampStroke(legacyBrush, c, radius, strength, height,
                    static_cast<uint32_t>(std::max(0, layer)), io.KeyShift, falloff);
            }
            if (stamped) {
                if (paintTool == PaintTool::PaintTexture) textureDirty = true;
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
