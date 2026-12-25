#include "TomCat/Core/Log.h"
#include "TomCat/Scene/TerrainData.h"
#include "TomCat/Scene/VoxelTerrainData.h"
#include "TomCat/Asset/MeshArtifact.h"
#include "TomCat/Asset/TimelineAsset.h"
#include "TomCat/Scene/MontagePlayer.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/BoneSampling.h"
#include "../../../Editor/TomCatInut/src/EditorPropertyTransaction.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/ParticleCore.h"
#include "TomCat/Scene/SpriteAnimation.h"
#include "TomCat/Renderer/PixelPerfect.h"
#include <glm/gtc/matrix_transform.hpp>
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Serialization/AssetReferenceVisitor.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Renderer/Renderer2D.h"

#include <yaml-cpp/yaml.h>

#include <array>
#include <chrono>
#include <numeric>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

	void Require(bool condition, const char* message)
	{
		if (!condition)
			throw std::runtime_error(message);
	}

	bool Near(float left, float right, float epsilon = 1.0e-5f)
	{
		return std::abs(left - right) <= epsilon;
	}

	bool Near(const glm::vec2& left, const glm::vec2& right,
		float epsilon = 1.0e-5f)
	{
		return Near(left.x, right.x, epsilon)
			&& Near(left.y, right.y, epsilon);
	}

	bool Near(const glm::vec4& left, const glm::vec4& right,
		float epsilon = 1.0e-5f)
	{
		return Near(left.x, right.x, epsilon)
			&& Near(left.y, right.y, epsilon)
			&& Near(left.z, right.z, epsilon)
			&& Near(left.w, right.w, epsilon);
	}

    void TestMultiSelectionPropertyTransaction()
    {
        auto scene=TomCat::CreateRef<TomCat::Scene>();
        auto first=scene->CreateEntity("First"), second=scene->CreateEntity("Second");
        first.AddComponent<TomCat::HealthComponent>().Current=20;
        second.AddComponent<TomCat::HealthComponent>().Current=90;
        const auto* descriptor=TomCat::ComponentRegistry::Get().Find(TomCat::UUID(TomCat::ComponentIds::Health));
        Require(descriptor!=nullptr,"Missing Health descriptor");
        const TomCat::PropertyDescriptor* maximum=nullptr;
        for(const auto& property:descriptor->Properties) if(property.StableName=="Maximum") maximum=&property;
        Require(maximum!=nullptr,"Missing Maximum property");
        std::string error;
        Require(!TomCat::EditorProperties::SetAll(*maximum,{first,second},int32_t(50),error),"Batch must reject invalid second target");
        Require(first.GetComponent<TomCat::HealthComponent>().Maximum==100 && second.GetComponent<TomCat::HealthComponent>().Maximum==100,"Rejected batch left a partial edit");
        Require(!error.empty(),"Rejected edit must retain validation reason");
        Require(TomCat::EditorProperties::SetAll(*maximum,{first,second},int32_t(150),error),"Valid batch was rejected");
        Require(first.GetComponent<TomCat::HealthComponent>().Maximum==150 && second.GetComponent<TomCat::HealthComponent>().Maximum==150,"Valid batch did not edit both targets");
        Require(error.empty(),"Successful batch retained stale error");

        first.AddComponent<TomCat::BoxCollider3D>().Offset = {1,2,3};
        second.AddComponent<TomCat::BoxCollider3D>().Offset = {4,5,6};
        const auto* box = TomCat::ComponentRegistry::Get().Find(TomCat::UUID(TomCat::ComponentIds::BoxCollider3D));
        const TomCat::PropertyDescriptor* offset = nullptr;
        if (box) for (const auto& property : box->Properties) if (property.StableName=="Offset") offset=&property;
        Require(offset && TomCat::EditorProperties::SetAll(*offset,{first,second},glm::vec3(7,2,3),error,0),
            "Mixed X edit failed");
        Require(first.GetComponent<TomCat::BoxCollider3D>().Offset == glm::vec3(7,2,3) &&
            second.GetComponent<TomCat::BoxCollider3D>().Offset == glm::vec3(7,5,6),
            "Mixed X edit overwrote other axes");
    }

	void TestTilemapEditingAndTransform()
	{
		TomCat::Tilemap2D tilemap;
		TomCat::TilemapCell overwritten;
		overwritten.Coordinate = { 2, 1 };
		overwritten.SpriteHandle = TomCat::AssetHandle(1001);
		TomCat::TilemapCell first;
		first.Coordinate = { -1, 0 };
		first.SpriteHandle = TomCat::AssetHandle(1002);
		TomCat::TilemapCell winner = overwritten;
		winner.SpriteHandle = TomCat::AssetHandle(1003);
		winner.RotationQuarterTurns = -1;
		tilemap.Cells = { overwritten, first, winner };

		TomCat::Tilemap2DRuntime::Normalize(tilemap);
		Require(tilemap.Cells.size() == 2,
			"Tilemap normalization did not remove duplicate coordinates");
		Require(tilemap.Cells[0].Coordinate == glm::ivec2(-1, 0)
			&& tilemap.Cells[1].Coordinate == glm::ivec2(2, 1),
			"Tilemap normalization did not produce row-major order");
		Require(tilemap.Cells[1].SpriteHandle == TomCat::AssetHandle(1003)
			&& tilemap.Cells[1].RotationQuarterTurns == 3,
			"Tilemap normalization did not preserve the last painted cell");
		Require(TomCat::Tilemap2DRuntime::FindCell(tilemap, { 2, 1 })
			== &tilemap.Cells[1], "Tilemap lookup missed a normalized cell");

		TomCat::TilemapCell replacement = tilemap.Cells[1];
		replacement.FlipY = true;
		replacement.RotationQuarterTurns = 5;
		Require(TomCat::Tilemap2DRuntime::SetCell(tilemap, replacement),
			"Tilemap replacement did not report a mutation");
		Require(!TomCat::Tilemap2DRuntime::SetCell(tilemap, replacement),
			"Tilemap accepted an identical replacement as a mutation");
		Require(TomCat::Tilemap2DRuntime::FindCell(tilemap, { 2, 1 })
			->RotationQuarterTurns == 1,
			"Tilemap replacement did not canonicalize rotation");

		TomCat::TilemapCell inserted;
		inserted.Coordinate = { 0, -2 };
		inserted.SpriteHandle = TomCat::AssetHandle(1004);
		Require(TomCat::Tilemap2DRuntime::SetCell(tilemap, inserted)
			&& tilemap.Cells.front().Coordinate == glm::ivec2(0, -2),
			"Tilemap insertion did not preserve row-major order");
		Require(TomCat::Tilemap2DRuntime::EraseCell(tilemap, { -1, 0 })
			&& !TomCat::Tilemap2DRuntime::EraseCell(tilemap, { -1, 0 }),
			"Tilemap erase did not distinguish present and missing cells");

		TomCat::Tilemap2D transformTilemap;
		transformTilemap.CellSize = { 2.0f, 3.0f };
		transformTilemap.CellGap = { 0.5f, 0.25f };
		TomCat::TilemapCell transformed;
		transformed.Coordinate = { 2, -1 };
		transformed.FlipX = true;
		transformed.RotationQuarterTurns = 1;
		const glm::mat4 matrix = TomCat::Tilemap2DRuntime::GetCellTransform(
			transformTilemap, transformed);
		const glm::vec4 origin = matrix * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
		const glm::vec4 xAxis = matrix * glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
		Require(Near(origin, glm::vec4(5.0f, -3.25f, 0.0f, 1.0f))
			&& Near(xAxis, glm::vec4(5.0f, -5.25f, 0.0f, 1.0f)),
			"Tilemap cell transform did not apply stride, rotation and flip");

		TomCat::Grid2D grid;
		grid.CellSize = { 4.0f, 5.0f };
		grid.CellGap = { 1.0f, 2.0f };
		const glm::mat4 gridMatrix = TomCat::Tilemap2DRuntime::GetCellTransform(
			transformTilemap, transformed, &grid);
		const glm::vec4 gridOrigin = gridMatrix
			* glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
		Require(Near(gridOrigin, glm::vec4(10.0f, -7.0f, 0.0f, 1.0f)),
			"Parent Grid2D did not override legacy Tilemap2D cell layout");
		grid.Layout = TomCat::GridCellLayout2D::Isometric;
		const glm::vec4 isometricOrigin =
			TomCat::Tilemap2DRuntime::GetCellTransform(
				transformTilemap, transformed, &grid)
			* glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
		Require(Near(isometricOrigin, glm::vec4(7.5f, 3.5f, 0.0f, 1.0f)),
			"Grid2D isometric layout transform is incorrect");

		using TomCat::Tilemap2DRuntime::GetCellRenderOrder;
		const glm::ivec2 lowerLeft{ -2, -1 };
		const glm::ivec2 lowerRight{ 3, -1 };
		const glm::ivec2 upperLeft{ -2, 4 };
		Require(GetCellRenderOrder(lowerLeft, TomCat::TilemapSortOrder2D::BottomLeft)
			< GetCellRenderOrder(lowerRight, TomCat::TilemapSortOrder2D::BottomLeft)
			&& GetCellRenderOrder(lowerRight, TomCat::TilemapSortOrder2D::BottomLeft)
			< GetCellRenderOrder(upperLeft, TomCat::TilemapSortOrder2D::BottomLeft),
			"Bottom-left tile render order is not row-major ascending");
		Require(GetCellRenderOrder(lowerRight, TomCat::TilemapSortOrder2D::BottomRight)
			< GetCellRenderOrder(lowerLeft, TomCat::TilemapSortOrder2D::BottomRight),
			"Bottom-right tile render order did not reverse X");
		Require(GetCellRenderOrder(upperLeft, TomCat::TilemapSortOrder2D::TopLeft)
			< GetCellRenderOrder(lowerLeft, TomCat::TilemapSortOrder2D::TopLeft),
			"Top-left tile render order did not reverse Y");
	}

	void TestTilemapCollisionMerge()
	{
		auto solidCell = [](glm::ivec2 coordinate,
			TomCat::TilemapCollisionMode2D mode
			= TomCat::TilemapCollisionMode2D::Solid)
		{
			TomCat::TilemapCell cell;
			cell.Coordinate = coordinate;
			cell.SpriteHandle = TomCat::AssetHandle(1001);
			cell.Collision = mode;
			return cell;
		};

		{
			TomCat::Tilemap2D tilemap;
			Require(TomCat::Tilemap2DRuntime::GenerateCollisionRects(tilemap, nullptr)
				.empty(), "an empty tilemap produced collision rects");
			TomCat::Tilemap2DRuntime::SetCell(tilemap, solidCell({ 0, 0 },
				TomCat::TilemapCollisionMode2D::OneWay));
			TomCat::Tilemap2DRuntime::SetCell(tilemap, solidCell({ 1, 0 },
				TomCat::TilemapCollisionMode2D::None));
			Require(TomCat::Tilemap2DRuntime::GenerateCollisionRects(tilemap, nullptr)
				.empty(),
				"OneWay and None cells must never produce collision rects");
		}

		{
			TomCat::Tilemap2D tilemap;
			TomCat::Tilemap2DRuntime::SetCell(tilemap, solidCell({ 3, -7 }));
			const auto rects = TomCat::Tilemap2DRuntime::GenerateCollisionRects(
				tilemap, nullptr);
			Require(rects.size() == 1, "a single solid cell did not merge");
			Require(rects[0].Min == glm::ivec2(3, -7)
				&& rects[0].Max == glm::ivec2(3, -7),
				"single-cell rect did not cover the authored cell");
		}

		{
			TomCat::Tilemap2D tilemap;
			for (int32_t y = 0; y < 3; ++y)
				for (int32_t x = 0; x < 4; ++x)
					TomCat::Tilemap2DRuntime::SetCell(tilemap,
						solidCell({ x, y }));
			const auto rects = TomCat::Tilemap2DRuntime::GenerateCollisionRects(
				tilemap, nullptr);
			Require(rects.size() == 1, "a full 4x3 block did not merge to one rect");
			Require(rects[0].Min == glm::ivec2(0, 0)
				&& rects[0].Max == glm::ivec2(3, 2),
				"block rect did not cover every authored cell");
		}

		{
			TomCat::Tilemap2D tilemap;
			TomCat::Tilemap2DRuntime::SetCell(tilemap, solidCell({ 0, 0 }));
			TomCat::Tilemap2DRuntime::SetCell(tilemap, solidCell({ 1, 0 }));
			TomCat::Tilemap2DRuntime::SetCell(tilemap, solidCell({ 2, 0 }));
			TomCat::Tilemap2DRuntime::SetCell(tilemap, solidCell({ 0, 1 }));
			const auto rects = TomCat::Tilemap2DRuntime::GenerateCollisionRects(
				tilemap, nullptr);
			Require(rects.size() == 2, "an L-shape did not merge into two rects");
			Require(rects[0].Min == glm::ivec2(0, 0)
				&& rects[0].Max == glm::ivec2(2, 0)
				&& rects[1].Min == glm::ivec2(0, 1)
				&& rects[1].Max == glm::ivec2(0, 1),
				"L-shape merge produced unexpected extents");
		}

		{
			TomCat::Tilemap2D tilemap;
			int64_t coveredCells = 0;
			for (int32_t y = 0; y < 3; ++y)
				for (int32_t x = 0; x < 3; ++x)
					if (x != 1 || y != 1)
						TomCat::Tilemap2DRuntime::SetCell(tilemap,
							solidCell({ x, y }));
			const auto rects = TomCat::Tilemap2DRuntime::GenerateCollisionRects(
				tilemap, nullptr);
			Require(!rects.empty(), "ring merge produced no rects");
			bool coversHole = false;
			for (const auto& rect : rects)
			{
				coveredCells += (int64_t(rect.Max.x) - rect.Min.x + 1)
					* (int64_t(rect.Max.y) - rect.Min.y + 1);
				coversHole = coversHole || (rect.Min.x <= 1 && 1 <= rect.Max.x
					&& rect.Min.y <= 1 && 1 <= rect.Max.y);
			}
			Require(coveredCells == 8,
				"merged rects must cover the 8 solid cells exactly once");
			Require(!coversHole, "the merge filled the ring's hole");
		}

		{
			TomCat::Tilemap2D tilemap;
			for (int32_t y = -2; y <= -1; ++y)
				for (int32_t x = -5; x <= -3; ++x)
					TomCat::Tilemap2DRuntime::SetCell(tilemap,
						solidCell({ x, y }));
			TomCat::Tilemap2DRuntime::SetCell(tilemap, solidCell({ -2, -1 },
				TomCat::TilemapCollisionMode2D::OneWay));
			const auto rects = TomCat::Tilemap2DRuntime::GenerateCollisionRects(
				tilemap, nullptr);
			Require(rects.size() == 1
				&& rects[0].Min == glm::ivec2(-5, -2)
				&& rects[0].Max == glm::ivec2(-3, -1),
				"negative-coordinate merge failed or included the OneWay cell");
		}

		{
			TomCat::Tilemap2D unsorted;
			std::vector<glm::ivec2> coordinates;
			for (int32_t y = -1; y <= 1; ++y)
				for (int32_t x = -2; x <= 2; ++x)
					coordinates.push_back({ x, y });
			for (auto iterator = coordinates.rbegin();
				iterator != coordinates.rend(); ++iterator)
				TomCat::Tilemap2DRuntime::SetCell(unsorted, solidCell(*iterator));
			TomCat::Tilemap2D sortedTilemap = unsorted;
			TomCat::Tilemap2DRuntime::Normalize(sortedTilemap);
			Require(TomCat::Tilemap2DRuntime::GenerateCollisionRects(unsorted, nullptr)
				== TomCat::Tilemap2DRuntime::GenerateCollisionRects(sortedTilemap,
					nullptr),
				"merge output depends on the sparse vector's order");
		}

		TomCat::Grid2D rectangleGrid;
		TomCat::Grid2D isometricGrid;
		isometricGrid.Layout = TomCat::GridCellLayout2D::Isometric;
		Require(TomCat::Tilemap2DRuntime::SupportsCollisionMerging(nullptr)
			&& TomCat::Tilemap2DRuntime::SupportsCollisionMerging(&rectangleGrid)
			&& !TomCat::Tilemap2DRuntime::SupportsCollisionMerging(&isometricGrid),
			"layout support classification is incorrect");
		TomCat::Tilemap2D tilemap;
		TomCat::Tilemap2DRuntime::SetCell(tilemap, solidCell({ 0, 0 }));
		Require(TomCat::Tilemap2DRuntime::GenerateCollisionRects(tilemap,
			&isometricGrid).empty(),
			"non-Rectangle grids must not produce merged rects");
	}

	const TomCat::ComponentDescriptor& RequireDescriptor(uint64_t typeId,
		std::string_view stableName, size_t propertyCount);

	void TestTilemapCollisionAndPostProcessPersistence()
	{
		RequireDescriptor(TomCat::ComponentIds::TilemapCollider2D,
			"TomCat.TilemapCollider2D", 6);
		RequireDescriptor(TomCat::ComponentIds::PostProcess2D,
			"TomCat.PostProcess2D", 16);

		auto scene = TomCat::CreateRef<TomCat::Scene>();
		TomCat::Entity entity = scene->CreateEntityWithUUID(
			TomCat::UUID(0x20260000000000f1ULL), "Collision fixture");
		std::string error;
		TomCat::ComponentRegistry& registry = TomCat::ComponentRegistry::Get();
		Require(registry.Add(entity, TomCat::UUID(TomCat::ComponentIds::Tilemap2D),
				error),
			"Tilemap2D descriptor add failed");
		Require(registry.Add(entity,
				TomCat::UUID(TomCat::ComponentIds::TilemapCollider2D), error),
			"TilemapCollider2D descriptor add failed on a Tilemap entity");
		Require(registry.Add(entity,
			TomCat::UUID(TomCat::ComponentIds::PostProcess2D), error),
			"PostProcess2D descriptor add failed");
		// Adding the collider without a Tilemap must be rejected.
		TomCat::Entity orphan = scene->CreateEntity("Collider orphan");
		Require(!registry.Add(orphan,
				TomCat::UUID(TomCat::ComponentIds::TilemapCollider2D), error)
			&& !orphan.HasComponent<TomCat::TilemapCollider2D>(),
			"TilemapCollider2D was accepted on an entity without a Tilemap");

		auto& tilemap = entity.GetComponent<TomCat::Tilemap2D>();
		auto paint = [](glm::ivec2 coordinate,
			TomCat::TilemapCollisionMode2D mode)
		{
			TomCat::TilemapCell cell;
			cell.Coordinate = coordinate;
			cell.SpriteHandle = TomCat::AssetHandle(4001);
			cell.Collision = mode;
			return cell;
		};
		TomCat::Tilemap2DRuntime::SetCell(tilemap,
			paint({ 0, 0 }, TomCat::TilemapCollisionMode2D::Solid));
		TomCat::Tilemap2DRuntime::SetCell(tilemap,
			paint({ 1, 0 }, TomCat::TilemapCollisionMode2D::OneWay));
		TomCat::Tilemap2DRuntime::SetCell(tilemap,
			paint({ 2, 0 }, TomCat::TilemapCollisionMode2D::None));

		auto& collider = entity.GetComponent<TomCat::TilemapCollider2D>();
		collider.CollisionLayer = 0x0f00;
		collider.CollisionMask = 0x0ff0;
		collider.Friction = 0.75f;
		collider.Restitution = 0.25f;
		collider.RestitutionThreshold = 0.6f;

		auto& post = entity.GetComponent<TomCat::PostProcess2D>();
		post.PaletteSwapEnabled = true;
		post.PaletteOldDark = { 0.1f, 0.2f, 0.3f, 1.0f };
		post.PaletteOldLight = { 0.2f, 0.3f, 0.4f, 1.0f };
		post.PaletteOldPrimary = { 0.3f, 0.4f, 0.5f, 1.0f };
		post.PaletteOldSecondary = { 0.4f, 0.5f, 0.6f, 1.0f };
		post.PaletteNewDark = { 0.6f, 0.5f, 0.4f, 1.0f };
		post.PaletteNewLight = { 0.7f, 0.6f, 0.5f, 1.0f };
		post.PaletteNewPrimary = { 0.8f, 0.7f, 0.6f, 1.0f };
		post.PaletteNewSecondary = { 0.9f, 0.8f, 0.7f, 1.0f };
		post.PaletteMatchThreshold = 0.06f;
		post.MaskEnabled = true;
		post.MaskProgress = 0.35f;
		post.MaskColor = { 0.15f, 0.18f, 0.2f, 1.0f };
		post.MaskSprite = TomCat::AssetHandle(7001);

		std::string document;
		Require(TomCat::SceneArchiveCodec::Encode(scene, document, error),
			"collision scene serialization failed");
		Require(document.find("TomCat.TilemapCollider2D") != std::string::npos
			&& document.find("TomCat.PostProcess2D") != std::string::npos
			&& document.find("Collision: 1") != std::string::npos,
			"collision scene component records are missing");

		auto decoded = TomCat::CreateRef<TomCat::Scene>();
		const std::vector<uint8_t> bytes(document.begin(), document.end());
		Require(TomCat::SceneArchiveCodec::Decode(bytes, decoded,
			"Advanced2DCollision.tomcat", false),
			"collision scene deserialization failed");
		TomCat::Entity loaded = decoded->FindEntityByUUID(entity.GetUUID());
		Require(loaded && loaded.HasComponent<TomCat::Tilemap2D>()
			&& loaded.HasComponent<TomCat::TilemapCollider2D>()
			&& loaded.HasComponent<TomCat::PostProcess2D>(),
			"collision components did not round-trip");
		const auto& loadedTilemap = loaded.GetComponent<TomCat::Tilemap2D>();
		Require(TomCat::Tilemap2DRuntime::FindCell(loadedTilemap, { 0, 0 })
				->Collision == TomCat::TilemapCollisionMode2D::Solid
			&& TomCat::Tilemap2DRuntime::FindCell(loadedTilemap, { 1, 0 })
				->Collision == TomCat::TilemapCollisionMode2D::OneWay
			&& TomCat::Tilemap2DRuntime::FindCell(loadedTilemap, { 2, 0 })
				->Collision == TomCat::TilemapCollisionMode2D::None,
			"cell collision modes did not round-trip");
		const auto& loadedCollider =
			loaded.GetComponent<TomCat::TilemapCollider2D>();
		Require(loadedCollider.CollisionLayer == collider.CollisionLayer
			&& loadedCollider.CollisionMask == collider.CollisionMask
			&& Near(loadedCollider.Friction, collider.Friction)
			&& Near(loadedCollider.Restitution, collider.Restitution)
			&& Near(loadedCollider.RestitutionThreshold,
				collider.RestitutionThreshold),
			"TilemapCollider2D values did not round-trip");
		const auto& loadedPost = loaded.GetComponent<TomCat::PostProcess2D>();
		Require(loadedPost.PaletteSwapEnabled
			&& Near(loadedPost.PaletteOldDark, post.PaletteOldDark)
			&& Near(loadedPost.PaletteNewSecondary, post.PaletteNewSecondary)
			&& Near(loadedPost.PaletteMatchThreshold, post.PaletteMatchThreshold)
			&& loadedPost.MaskEnabled
			&& Near(loadedPost.MaskProgress, post.MaskProgress)
			&& Near(loadedPost.MaskColor, post.MaskColor)
			&& loadedPost.MaskSprite == post.MaskSprite,
			"PostProcess2D values did not round-trip");

		// Scenes written before the Collision field existed carry no key per
		// cell; decoding them must keep every cell at the None default.
		YAML::Node root = YAML::Load(document);
		for (const YAML::Node& entityNode : root["Entities"])
		{
			for (const YAML::Node& record : entityNode["Components"])
			{
				if (record["StableName"].as<std::string>()
					!= "TomCat.Tilemap2D")
					continue;
				for (YAML::Node cellNode : record["Properties"]["Cells"])
					cellNode.remove("Collision");
			}
		}
		const std::string legacyDocument = YAML::Dump(root);
		const std::vector<uint8_t> legacyBytes(legacyDocument.begin(),
			legacyDocument.end());
		auto legacyDecoded = TomCat::CreateRef<TomCat::Scene>();
		Require(TomCat::SceneArchiveCodec::Decode(legacyBytes, legacyDecoded,
			"Advanced2DLegacy.tomcat", false),
			"legacy collision-free scene deserialization failed");
		TomCat::Entity legacy =
			legacyDecoded->FindEntityByUUID(entity.GetUUID());
		const auto& legacyTilemap = legacy.GetComponent<TomCat::Tilemap2D>();
		Require(TomCat::Tilemap2DRuntime::FindCell(legacyTilemap, { 0, 0 })
				->Collision == TomCat::TilemapCollisionMode2D::None
			&& TomCat::Tilemap2DRuntime::FindCell(legacyTilemap, { 1, 0 })
				->Collision == TomCat::TilemapCollisionMode2D::None,
			"cells without a persisted Collision key must load as None");

		const TomCat::Ref<TomCat::Scene> cloned = TomCat::Scene::Copy(decoded);
		TomCat::Entity clonedEntity = cloned
			? cloned->FindEntityByUUID(entity.GetUUID()) : TomCat::Entity{};
		Require(clonedEntity
			&& TomCat::Tilemap2DRuntime::FindCell(
				clonedEntity.GetComponent<TomCat::Tilemap2D>(), { 0, 0 })
				->Collision == TomCat::TilemapCollisionMode2D::Solid
			&& clonedEntity.GetComponent<TomCat::TilemapCollider2D>()
				.CollisionLayer == collider.CollisionLayer
			&& clonedEntity.GetComponent<TomCat::PostProcess2D>().MaskEnabled,
			"Scene clone dropped tilemap collision or post-process data");
	}

	void TestSpriteRendererFlipPersistence()
	{
		using namespace TomCat;
		// The UV mirror helper swaps one axis at a time and never both ranges.
		glm::vec2 uvMin(0.25f, 0.5f), uvMax(0.75f, 0.9f);
		Renderer2D::ApplySpriteFlip(true, false, uvMin, uvMax);
		Require(uvMin == glm::vec2(0.75f, 0.5f) && uvMax == glm::vec2(0.25f, 0.9f),
			"FlipX must swap only the U range");
		Renderer2D::ApplySpriteFlip(false, true, uvMin, uvMax);
		Require(uvMin == glm::vec2(0.75f, 0.9f) && uvMax == glm::vec2(0.25f, 0.5f),
			"FlipY must swap only the V range");

		auto scene = CreateRef<Scene>();
		Entity entity = scene->CreateEntity("Sprite flip");
		auto& renderer = entity.AddComponent<SpriteRenderer>();
		renderer.FlipX = true;
		renderer.FlipY = true;
		std::string document;
		std::string error;
		Require(SceneArchiveCodec::Encode(scene, document, error),
			"sprite flip scene serialization failed");
		Require(document.find("FlipX") != std::string::npos
			&& document.find("FlipY") != std::string::npos,
			"sprite flip keys are missing from the archive");

		auto decoded = CreateRef<Scene>();
		const std::vector<uint8_t> bytes(document.begin(), document.end());
		Require(SceneArchiveCodec::Decode(bytes, decoded, "SpriteFlip.tomcat",
			false), "sprite flip scene deserialization failed");
		Entity loaded = decoded->FindEntityByUUID(entity.GetUUID());
		Require(loaded && loaded.GetComponent<SpriteRenderer>().FlipX
			&& loaded.GetComponent<SpriteRenderer>().FlipY,
			"sprite flip flags did not round-trip");

		const Ref<Scene> cloned = Scene::Copy(decoded);
		Entity clonedEntity = cloned
			? cloned->FindEntityByUUID(entity.GetUUID()) : Entity{};
		Require(clonedEntity && clonedEntity.GetComponent<SpriteRenderer>().FlipX
			&& clonedEntity.GetComponent<SpriteRenderer>().FlipY,
			"Scene clone dropped the sprite flip flags");

		// Records saved before schema 3 carry no FlipX/FlipY entries; the
		// registry upgrade must decode them with mirroring off.
		YAML::Node root = YAML::Load(document);
		bool downgraded = false;
		for (const YAML::Node& entityNode : root["Entities"])
		{
			// Scene 11 mirrors every component as a legacy flat map next to
			// the registry payload; a pre-schema-3 record has neither key.
			if (YAML::Node legacy = entityNode["SpriteRenderer"])
			{
				legacy.remove("FlipX");
				legacy.remove("FlipY");
			}
			for (YAML::Node record : entityNode["Components"])
			{
				if (record["StableName"].as<std::string>()
					!= "TomCat.SpriteRenderer")
					continue;
				YAML::Node kept(YAML::NodeType::Sequence);
				for (const YAML::Node& property : record["Properties"])
				{
					const std::string name =
						property["StableName"].as<std::string>();
					if (name != "FlipX" && name != "FlipY")
						kept.push_back(property);
				}
				record["Properties"] = kept;
				record["SchemaVersion"] = 2;
				downgraded = true;
			}
		}
		Require(downgraded, "downgrade fixture lost the SpriteRenderer record");
		const std::string legacyDocument = YAML::Dump(root);
		const std::vector<uint8_t> legacyBytes(legacyDocument.begin(),
			legacyDocument.end());
		auto legacyDecoded = CreateRef<Scene>();
		Require(SceneArchiveCodec::Decode(legacyBytes, legacyDecoded,
			"SpriteFlipLegacy.tomcat", false),
			"schema-2 sprite renderer record without flip keys failed to decode");
		Entity legacy = legacyDecoded->FindEntityByUUID(entity.GetUUID());
		Require(legacy && !legacy.GetComponent<SpriteRenderer>().FlipX
			&& !legacy.GetComponent<SpriteRenderer>().FlipY,
			"schema-2 upgrade must default the flip flags to false");
	}

	void TestMirrorPayloadRepair()
	{
		using namespace TomCat;
		auto scene = CreateRef<Scene>();
		Entity entity = scene->CreateEntity("Mirror repair");
		auto& renderer = entity.AddComponent<SpriteRenderer>();
		renderer.TilingFactor = 2.5f;
		std::string document;
		std::string error;
		Require(SceneArchiveCodec::Encode(scene, document, error),
			"mirror repair fixture encode failed");

		// Simulate a hand edit that only touches the legacy flat map: the
		// registry payload still says 2.5, decoding must adopt the payload.
		YAML::Node root = YAML::Load(document);
		bool tampered = false;
		for (const YAML::Node& entityNode : root["Entities"])
			if (YAML::Node legacy = entityNode["SpriteRenderer"])
			{
				legacy["TilingFactor"] = 9.0f;
				tampered = true;
			}
		Require(tampered, "mirror repair fixture lost its legacy map");
		const std::string tamperedDocument = YAML::Dump(root);
		auto decoded = CreateRef<Scene>();
		const std::vector<uint8_t> bytes(tamperedDocument.begin(),
			tamperedDocument.end());
		Require(SceneArchiveCodec::Decode(bytes, decoded, "MirrorRepair.tomcat",
			false), "a hand-edited legacy field must not reject the scene");
		Entity repaired = decoded->FindEntityByUUID(entity.GetUUID());
		Require(repaired && Near(repaired.GetComponent<SpriteRenderer>().TilingFactor, 2.5f),
			"mirror repair must adopt the registry payload value");

		// The repaired scene re-encodes with both representations agreeing,
		// so the file stops warning on every later load.
		std::string reconciled;
		Require(SceneArchiveCodec::Encode(decoded, reconciled, error),
			"repaired scene re-encode failed");
		auto redecoded = CreateRef<Scene>();
		const std::vector<uint8_t> reconciledBytes(reconciled.begin(),
			reconciled.end());
		Require(SceneArchiveCodec::Decode(reconciledBytes, redecoded,
			"MirrorRepairRe.tomcat", false),
			"repaired scene did not round-trip cleanly");
		Entity reread = redecoded->FindEntityByUUID(entity.GetUUID());
		Require(reread && Near(reread.GetComponent<SpriteRenderer>().TilingFactor, 2.5f),
			"repaired scene lost its payload value on round-trip");
	}

	TomCat::ParticleSystem2D MakeParticleFixture()
	{
		TomCat::ParticleSystem2D system;
		system.PlayOnStart = false;
		system.Loop = true;
		system.Duration = 2.0f;
		system.EmissionRate = 12.0f;
		system.MaxParticles = 64;
		system.StartLifetime = 3.0f;
		system.StartSpeed = 4.0f;
		system.StartSize = 0.8f;
		system.EndSize = 0.2f;
		system.GravityScale = 0.35f;
		system.Direction = { 1.0f, 0.25f };
		system.SpreadDegrees = 70.0f;
		system.StartColor = { 1.0f, 0.8f, 0.4f, 1.0f };
		system.EndColor = { 0.2f, 0.4f, 1.0f, 0.0f };
		system.Seed = 0x12345678u;
		return system;
	}

	void RequireSameParticleState(const TomCat::ParticleSystem2D& left,
		const TomCat::ParticleSystem2D& right)
	{
		Require(left.RuntimePlaying == right.RuntimePlaying
			&& left.RuntimeInitialized == right.RuntimeInitialized
			&& Near(left.RuntimeTime, right.RuntimeTime)
			&& Near(left.RuntimeEmissionAccumulator,
				right.RuntimeEmissionAccumulator)
			&& left.RuntimeRandomState == right.RuntimeRandomState
			&& left.RuntimeParticles.size() == right.RuntimeParticles.size(),
			"Particle replay diverged in system runtime state");
		for (size_t index = 0; index < left.RuntimeParticles.size(); ++index)
		{
			const TomCat::Particle2D& a = left.RuntimeParticles[index];
			const TomCat::Particle2D& b = right.RuntimeParticles[index];
			Require(Near(a.Position, b.Position) && Near(a.Velocity, b.Velocity)
				&& Near(a.Age, b.Age) && Near(a.Lifetime, b.Lifetime)
				&& Near(a.StartSize, b.StartSize) && Near(a.EndSize, b.EndSize),
				"Particle replay diverged in particle state");
		}
	}

	void TestDeterministicParticleRuntime()
	{
		TomCat::ParticleSystem2D forwardProbe;
		Require(Near(forwardProbe.Direction, glm::vec2(1.0f, 0.0f)),
			"ParticleSystem2D default forward stopped using local +X");
		forwardProbe.PlayOnStart = false;
		forwardProbe.EmissionRate = 1.0f;
		forwardProbe.MaxParticles = 1;
		forwardProbe.StartSpeed = 3.0f;
		forwardProbe.SpreadDegrees = 0.0f;
		forwardProbe.GravityScale = 0.0f;
		forwardProbe.Direction = glm::vec2(0.0f);
		TomCat::ParticleSystem2DRuntime::Play(forwardProbe);
		TomCat::ParticleSystem2DRuntime::Update(forwardProbe, 1.0f);
		Require(forwardProbe.RuntimeParticles.size() == 1
			&& Near(forwardProbe.RuntimeParticles.front().Velocity,
				glm::vec2(3.0f, 0.0f)),
			"ParticleSystem2D zero direction did not fall back to local +X");

		TomCat::ParticleSystem2D system = MakeParticleFixture();
		system.RuntimePlaying = true;
		system.RuntimeInitialized = true;
		system.RuntimeTime = 9.0f;
		system.RuntimeEmissionAccumulator = 0.5f;
		system.RuntimeRandomState = 99;
		system.RuntimeParticles.push_back({});
		TomCat::ParticleSystem2DRuntime::Reset(system);
		Require(!system.RuntimePlaying && !system.RuntimeInitialized
			&& Near(system.RuntimeTime, 0.0f)
			&& Near(system.RuntimeEmissionAccumulator, 0.0f)
			&& system.RuntimeRandomState == system.Seed
			&& system.RuntimeParticles.empty(),
			"Particle reset left transient runtime state behind");

		constexpr std::array<float, 4> steps{ 0.05f, 0.12f, 0.07f, 0.2f };
		TomCat::ParticleSystem2DRuntime::Play(system);
		for (float step : steps)
			TomCat::ParticleSystem2DRuntime::Update(system, step);
		Require(!system.RuntimeParticles.empty(),
			"Particle fixture did not emit particles");
		const TomCat::ParticleSystem2D firstRun = system;

		TomCat::ParticleSystem2DRuntime::Reset(system);
		TomCat::ParticleSystem2DRuntime::Play(system);
		for (float step : steps)
			TomCat::ParticleSystem2DRuntime::Update(system, step);
		RequireSameParticleState(firstRun, system);

		const TomCat::Particle2D sampled{
			{}, {}, 1.5f, 3.0f, 0.8f, 0.2f };
		Require(Near(TomCat::ParticleSystem2DRuntime::EvaluateSize(sampled), 0.5f)
			&& Near(TomCat::ParticleSystem2DRuntime::EvaluateColor(system, sampled),
				glm::vec4(0.6f, 0.6f, 0.7f, 0.5f)),
			"Particle lifetime interpolation is incorrect");

		TomCat::ParticleSystem2D oneShot = MakeParticleFixture();
		oneShot.Loop = false;
		// Binary-exact values keep the boundary assertion independent of decimal
		// floating point rounding while still forcing the final update past Duration.
		oneShot.Duration = 0.375f;
		oneShot.EmissionRate = 16.0f;
		oneShot.StartLifetime = 10.0f;
		TomCat::ParticleSystem2DRuntime::Play(oneShot);
		TomCat::ParticleSystem2DRuntime::Update(oneShot, 0.25f);
		Require(oneShot.RuntimePlaying && oneShot.RuntimeParticles.size() == 4,
			"Non-looping particles stopped before Duration");
		TomCat::ParticleSystem2DRuntime::Update(oneShot, 0.25f);
		Require(!oneShot.RuntimePlaying && oneShot.RuntimeParticles.size() == 6,
			"Non-looping particles did not clamp emission to Duration");
		const size_t stoppedCount = oneShot.RuntimeParticles.size();
		TomCat::ParticleSystem2DRuntime::Update(oneShot, 0.5f);
		Require(!oneShot.RuntimePlaying
			&& oneShot.RuntimeParticles.size() == stoppedCount,
			"Non-looping particles continued emitting after Duration");

		TomCat::ParticleSystem2D zeroSeed;
		zeroSeed.Seed = 0;
		TomCat::ParticleSystem2DRuntime::Reset(zeroSeed);
		Require(zeroSeed.RuntimeRandomState == 1,
			"Particle reset did not canonicalize a zero seed");
	}

	void TestLightAttenuation()
	{
		using TomCat::Light2DRuntime::EvaluateAttenuation;
		Require(Near(EvaluateAttenuation(0.0f, 10.0f, 2.0f), 1.0f)
			&& Near(EvaluateAttenuation(5.0f, 10.0f, 1.0f), 0.5f)
			&& Near(EvaluateAttenuation(5.0f, 10.0f, 2.0f), 0.25f)
			&& Near(EvaluateAttenuation(10.0f, 10.0f, 1.0f), 0.0f)
			&& Near(EvaluateAttenuation(15.0f, 10.0f, 1.0f), 0.0f)
			&& Near(EvaluateAttenuation(-2.0f, 10.0f, 1.0f), 1.0f)
			&& Near(EvaluateAttenuation(1.0f, 0.0f, 1.0f), 0.0f)
			&& Near(EvaluateAttenuation(
				(std::numeric_limits<float>::quiet_NaN)(), 10.0f, 1.0f), 0.0f),
			"Light2D attenuation does not match the authored radius/falloff curve");
	}

	const TomCat::ComponentDescriptor& RequireDescriptor(uint64_t typeId,
		std::string_view stableName, size_t propertyCount)
	{
		const TomCat::ComponentDescriptor* descriptor =
			TomCat::ComponentRegistry::Get().Find(TomCat::UUID(typeId));
		Require(descriptor != nullptr && descriptor->StableName == stableName
			&& descriptor->Properties.size() == propertyCount
			&& descriptor->Add && descriptor->Remove && descriptor->Copy
			&& descriptor->Encode && descriptor->Decode
			&& descriptor->InspectorVisible && descriptor->UseGenericInspector
			&& descriptor->AddableInInspector,
			("Incomplete descriptor: " + std::string(stableName)).c_str());
		return *descriptor;
	}

	void TestRegistrySceneRoundTripAndReferences()
	{
		RequireDescriptor(TomCat::ComponentIds::Tilemap2D,
			"TomCat.Tilemap2D", 5);
		RequireDescriptor(TomCat::ComponentIds::ParticleSystem2D,
			"TomCat.ParticleSystem2D", 19);
		RequireDescriptor(TomCat::ComponentIds::Light2D,
			"TomCat.Light2D", 6);
		RequireDescriptor(TomCat::ComponentIds::Grid2D,
			"TomCat.Grid2D", 4);
		RequireDescriptor(TomCat::ComponentIds::TilemapRenderer2D,
			"TomCat.TilemapRenderer2D", 7);

		auto scene = TomCat::CreateRef<TomCat::Scene>();
		TomCat::Entity entity = scene->CreateEntityWithUUID(
			TomCat::UUID(0x2026000000000001ULL), "Advanced 2D Fixture");
		std::string error;
		TomCat::ComponentRegistry& registry = TomCat::ComponentRegistry::Get();
		Require(registry.Add(entity, TomCat::UUID(TomCat::ComponentIds::Tilemap2D),
			error) && registry.Add(entity,
				TomCat::UUID(TomCat::ComponentIds::ParticleSystem2D), error)
			&& registry.Add(entity, TomCat::UUID(TomCat::ComponentIds::Light2D),
				error)
			&& registry.Add(entity, TomCat::UUID(TomCat::ComponentIds::Grid2D), error)
			&& registry.Add(entity,
				TomCat::UUID(TomCat::ComponentIds::TilemapRenderer2D), error),
			"Advanced 2D descriptors could not add their components");
		Require(registry.Has(entity, TomCat::UUID(TomCat::ComponentIds::Tilemap2D))
			&& registry.Has(entity,
				TomCat::UUID(TomCat::ComponentIds::ParticleSystem2D))
			&& registry.Has(entity, TomCat::UUID(TomCat::ComponentIds::Light2D))
			&& registry.Has(entity, TomCat::UUID(TomCat::ComponentIds::Grid2D))
			&& registry.Has(entity,
				TomCat::UUID(TomCat::ComponentIds::TilemapRenderer2D)),
			"Advanced 2D registry membership is incorrect");

		auto& grid = entity.GetComponent<TomCat::Grid2D>();
		grid.CellSize = { 3.0f, 1.5f };
		grid.CellGap = { 0.25f, 0.5f };
		grid.Layout = TomCat::GridCellLayout2D::Hexagon;
		grid.Swizzle = TomCat::GridCellSwizzle2D::YXZ;
		auto& tileRenderer = entity.GetComponent<TomCat::TilemapRenderer2D>();
		tileRenderer.Enabled = false;
		tileRenderer.SortOrder = TomCat::TilemapSortOrder2D::TopRight;
		tileRenderer.Mode = TomCat::TilemapRendererMode2D::Individual;
		tileRenderer.DetectChunkCulling = TomCat::TilemapChunkCulling2D::Manual;
		tileRenderer.SortingLayer = 8;
		tileRenderer.OrderInLayer = -4;
		tileRenderer.MaterialHandle = TomCat::AssetHandle(6001);

		auto& tilemap = entity.GetComponent<TomCat::Tilemap2D>();
		tilemap.Enabled = false;
		tilemap.CellSize = { 1.25f, 2.5f };
		tilemap.CellGap = { 0.25f, -0.5f };
		tilemap.SortingLayer = -3;
		tilemap.OrderInLayer = 11;
		TomCat::TilemapCell cellA;
		cellA.Coordinate = { 4, -2 };
		cellA.SpriteHandle = TomCat::AssetHandle(4001);
		cellA.Tint = { 0.1f, 0.2f, 0.3f, 0.4f };
		cellA.FlipX = true;
		cellA.RotationQuarterTurns = 3;
		TomCat::TilemapCell cellB;
		cellB.Coordinate = { -1, 3 };
		cellB.SpriteHandle = TomCat::AssetHandle(4002);
		cellB.Tint = { 0.9f, 0.8f, 0.7f, 0.6f };
		cellB.FlipY = true;
		cellB.RotationQuarterTurns = 2;
		tilemap.Cells = { cellB, cellA };

		auto& particles = entity.GetComponent<TomCat::ParticleSystem2D>();
		particles.Enabled = false;
		particles.PlayOnStart = false;
		particles.Loop = false;
		particles.Duration = 2.75f;
		particles.EmissionRate = 17.5f;
		particles.MaxParticles = 37;
		particles.StartLifetime = 3.25f;
		particles.StartSpeed = 2.5f;
		particles.StartSize = 0.8f;
		particles.EndSize = 0.1f;
		particles.GravityScale = 0.4f;
		particles.Direction = { 0.6f, 0.8f };
		particles.SpreadDegrees = 42.0f;
		particles.StartColor = { 0.9f, 0.7f, 0.5f, 1.0f };
		particles.EndColor = { 0.2f, 0.3f, 0.4f, 0.1f };
		particles.SpriteHandle = TomCat::AssetHandle(5001);
		particles.SortingLayer = -2;
		particles.OrderInLayer = 9;
		particles.Seed = 991;
		particles.RuntimePlaying = true;
		particles.RuntimeInitialized = true;
		particles.RuntimeTime = 8.0f;
		particles.RuntimeParticles.push_back({});

		auto& light = entity.GetComponent<TomCat::Light2D>();
		light.Enabled = false;
		light.Type = TomCat::Light2DType::Global;
		light.Color = { 0.3f, 0.5f, 0.7f, 0.9f };
		light.Intensity = 2.25f;
		light.Radius = 13.5f;
		light.Falloff = 1.75f;

		std::string document;
		Require(TomCat::SceneArchiveCodec::Encode(scene, document, error),
			"Advanced 2D Scene 11 serialization failed");
		Require(document.find("TomCat.Tilemap2D") != std::string::npos
			&& document.find("TomCat.ParticleSystem2D") != std::string::npos
			&& document.find("TomCat.Light2D") != std::string::npos
			&& document.find("TomCat.Grid2D") != std::string::npos
			&& document.find("TomCat.TilemapRenderer2D") != std::string::npos,
			"Advanced 2D Scene 11 component records are missing");

		const YAML::Node root = YAML::Load(document);
		bool sawTileA = false;
		bool sawTileB = false;
		bool sawParticle = false;
		bool sawMaterial = false;
		Require(TomCat::AssetReferenceVisitor::VisitScene(root,
			[&](const TomCat::SerializedAssetReference& reference)
			{
				const uint64_t handle = static_cast<uint64_t>(reference.Handle);
				sawTileA = sawTileA || (reference.Kind
					== TomCat::SerializedAssetReferenceKind::TilemapCell
					&& handle == 4001
					&& reference.ExpectedType == TomCat::AssetType::Texture2D);
				sawTileB = sawTileB || (reference.Kind
					== TomCat::SerializedAssetReferenceKind::TilemapCell
					&& handle == 4002
					&& reference.ExpectedType == TomCat::AssetType::Texture2D);
				sawParticle = sawParticle || (reference.Kind
					== TomCat::SerializedAssetReferenceKind::Particle
					&& handle == 5001
					&& reference.ExpectedType == TomCat::AssetType::Texture2D);
				sawMaterial = sawMaterial || (reference.Kind
					== TomCat::SerializedAssetReferenceKind::Material
					&& handle == 6001
					&& reference.ExpectedType == TomCat::AssetType::Material);
				return true;
			}, error) && sawTileA && sawTileB && sawParticle && sawMaterial,
			"Cook traversal missed a Tilemap or Particle Sprite reference");

		auto decoded = TomCat::CreateRef<TomCat::Scene>();
		const std::vector<uint8_t> bytes(document.begin(), document.end());
		Require(TomCat::SceneArchiveCodec::Decode(bytes, decoded,
			"Advanced2DRegression.tomcat", false),
			"Advanced 2D Scene 11 deserialization failed");
		TomCat::Entity loaded = decoded->FindEntityByUUID(entity.GetUUID());
		Require(loaded && loaded.HasComponent<TomCat::Tilemap2D>()
			&& loaded.HasComponent<TomCat::ParticleSystem2D>()
			&& loaded.HasComponent<TomCat::Light2D>()
			&& loaded.HasComponent<TomCat::Grid2D>()
			&& loaded.HasComponent<TomCat::TilemapRenderer2D>(),
			"Advanced 2D components did not round-trip");

		const auto& loadedTilemap = loaded.GetComponent<TomCat::Tilemap2D>();
		Require(!loadedTilemap.Enabled
			&& Near(loadedTilemap.CellSize, tilemap.CellSize)
			&& Near(loadedTilemap.CellGap, tilemap.CellGap)
			&& loadedTilemap.SortingLayer == tilemap.SortingLayer
			&& loadedTilemap.OrderInLayer == tilemap.OrderInLayer
			&& loadedTilemap.Cells.size() == 2,
			"Tilemap authoring values did not round-trip");
		const TomCat::TilemapCell* loadedA =
			TomCat::Tilemap2DRuntime::FindCell(loadedTilemap, cellA.Coordinate);
		const TomCat::TilemapCell* loadedB =
			TomCat::Tilemap2DRuntime::FindCell(loadedTilemap, cellB.Coordinate);
		Require(loadedA && loadedB
			&& loadedA->SpriteHandle == cellA.SpriteHandle
			&& Near(loadedA->Tint, cellA.Tint) && loadedA->FlipX
			&& loadedA->RotationQuarterTurns == 3
			&& loadedB->SpriteHandle == cellB.SpriteHandle
			&& Near(loadedB->Tint, cellB.Tint) && loadedB->FlipY
			&& loadedB->RotationQuarterTurns == 2,
			"Tilemap cells did not round-trip");

		const auto& loadedParticles =
			loaded.GetComponent<TomCat::ParticleSystem2D>();
		Require(!loadedParticles.Enabled && !loadedParticles.PlayOnStart
			&& !loadedParticles.Loop
			&& Near(loadedParticles.Duration, particles.Duration)
			&& Near(loadedParticles.EmissionRate, particles.EmissionRate)
			&& loadedParticles.MaxParticles == particles.MaxParticles
			&& Near(loadedParticles.StartLifetime, particles.StartLifetime)
			&& Near(loadedParticles.StartSpeed, particles.StartSpeed)
			&& Near(loadedParticles.StartSize, particles.StartSize)
			&& Near(loadedParticles.EndSize, particles.EndSize)
			&& Near(loadedParticles.GravityScale, particles.GravityScale)
			&& Near(loadedParticles.Direction, particles.Direction)
			&& Near(loadedParticles.SpreadDegrees, particles.SpreadDegrees)
			&& Near(loadedParticles.StartColor, particles.StartColor)
			&& Near(loadedParticles.EndColor, particles.EndColor)
			&& loadedParticles.SpriteHandle == particles.SpriteHandle
			&& loadedParticles.SortingLayer == particles.SortingLayer
			&& loadedParticles.OrderInLayer == particles.OrderInLayer
			&& loadedParticles.Seed == particles.Seed,
			"Particle authoring values did not round-trip");
		Require(!loadedParticles.RuntimePlaying
			&& !loadedParticles.RuntimeInitialized
			&& Near(loadedParticles.RuntimeTime, 0.0f)
			&& loadedParticles.RuntimeParticles.empty(),
			"Particle transient runtime values leaked into Scene persistence");

		const auto& loadedLight = loaded.GetComponent<TomCat::Light2D>();
		Require(!loadedLight.Enabled && loadedLight.Type == light.Type
			&& Near(loadedLight.Color, light.Color)
			&& Near(loadedLight.Intensity, light.Intensity)
			&& Near(loadedLight.Radius, light.Radius)
			&& Near(loadedLight.Falloff, light.Falloff),
			"Light authoring values did not round-trip");

		const auto& loadedGrid = loaded.GetComponent<TomCat::Grid2D>();
		const auto& loadedRenderer =
			loaded.GetComponent<TomCat::TilemapRenderer2D>();
		Require(Near(loadedGrid.CellSize, grid.CellSize)
			&& Near(loadedGrid.CellGap, grid.CellGap)
			&& loadedGrid.Layout == grid.Layout
			&& loadedGrid.Swizzle == grid.Swizzle,
			"Grid2D authoring values did not round-trip");
		Require(!loadedRenderer.Enabled
			&& loadedRenderer.SortOrder == tileRenderer.SortOrder
			&& loadedRenderer.Mode == tileRenderer.Mode
			&& loadedRenderer.DetectChunkCulling
				== tileRenderer.DetectChunkCulling
			&& loadedRenderer.SortingLayer == tileRenderer.SortingLayer
			&& loadedRenderer.OrderInLayer == tileRenderer.OrderInLayer
			&& loadedRenderer.MaterialHandle == tileRenderer.MaterialHandle,
			"TilemapRenderer2D authoring values did not round-trip");

		const TomCat::Ref<TomCat::Scene> cloned = TomCat::Scene::Copy(decoded);
		const TomCat::Entity clonedEntity = cloned
			? cloned->FindEntityByUUID(entity.GetUUID()) : TomCat::Entity{};
		Require(clonedEntity
			&& clonedEntity.HasComponent<TomCat::Grid2D>()
			&& clonedEntity.HasComponent<TomCat::TilemapRenderer2D>()
			&& clonedEntity.GetComponent<TomCat::TilemapRenderer2D>().MaterialHandle
				== tileRenderer.MaterialHandle,
			"Scene clone omitted the Unity-style Tilemap components");
		Require(registry.Remove(entity,
			TomCat::UUID(TomCat::ComponentIds::TilemapRenderer2D), error)
			&& registry.Remove(entity, TomCat::UUID(TomCat::ComponentIds::Grid2D),
				error)
			&& !entity.HasComponent<TomCat::TilemapRenderer2D>()
			&& !entity.HasComponent<TomCat::Grid2D>(),
			"Component registry could not clear Tilemap renderer/grid data");
	}

}

	void TestPixelPerfectFrameAndPersistence()
	{
		using TomCat::ComputePixelPerfectFrame;
		const glm::mat4 camera = glm::translate(glm::mat4(1.0f),
			glm::vec3(1.234f, -0.567f, -5.0f));

		// 1440x810 fits 320x180 four times: scale 4, 1280x720 centred.
		TomCat::PixelPerfectFrame frame = ComputePixelPerfectFrame(1440, 810, 320, 180,
			100.0f, camera, 0.0f, 100.0f);
		Require(frame.Valid && frame.Scale == 4 && frame.ContentWidth == 1280
			&& frame.ContentHeight == 720 && frame.ContentX == 80 && frame.ContentY == 45,
			"Pixel-perfect frame must pick the largest integer scale and centre it");
		Require(Near(frame.CameraTransform[3].x, 1.23f)
			&& Near(frame.CameraTransform[3].y, -0.57f)
			&& Near(frame.CameraTransform[3].z, -5.0f),
			"Pixel-perfect camera must snap x/y to the 1/PPU grid and keep z");

		// The content rectangle must cover exactly the reference resolution:
		// world width 320/100 units mapped across 1280 screen pixels.
		const glm::mat4 viewProjection = frame.Projection * glm::inverse(frame.CameraTransform);
		const auto toScreen = [&](float x, float y)
		{
			const glm::vec4 clip = viewProjection * glm::vec4(x, y, 0.0f, 1.0f);
			return glm::vec2((clip.x * 0.5f + 0.5f) * 1440.0f, (clip.y * 0.5f + 0.5f) * 810.0f);
		};
		const glm::vec2 centre = toScreen(1.23f, -0.57f);
		const glm::vec2 oneUnit = toScreen(1.24f, -0.56f);
		Require(Near(centre.x, 720.0f) && Near(centre.y, 405.0f),
			"Snapped camera position must map to the content centre");
		// Screen positions come from float matrices on ~1000-pixel values, so
		// allow a thousandth of a pixel.
		const glm::vec2 step = oneUnit - centre;
		Require(Near(step.x, 4.0f, 1.0e-3f) && Near(step.y, 4.0f, 1.0e-3f),
			("One reference pixel must span exactly Scale screen pixels, got "
				+ std::to_string(step.x) + " x " + std::to_string(step.y)).c_str());

		const auto fine = ComputePixelPerfectFrame(1440, 810, 320, 180,
			100.0f, camera, 0.0f, 100.0f, true);
		Require(fine.ContentWidth == frame.ContentWidth && fine.Projection == frame.Projection
			&& Near(fine.WorldUnitsPerPixel, 0.0025f)
			&& Near(fine.CameraTransform[3].x, 1.235f),
			"Screen-pixel snapping must preserve framing at integer zoom");

		// Smaller than the reference: scale 1 and crop, still valid.
		frame = ComputePixelPerfectFrame(200, 100, 320, 180, 100.0f, camera, 0.0f, 100.0f);
		Require(frame.Valid && frame.Scale == 1 && frame.ContentWidth == 200
			&& frame.ContentHeight == 100 && frame.ContentX == 0 && frame.ContentY == 0,
			"A small viewport must fall back to scale 1 and crop");
		Require(!ComputePixelPerfectFrame(0, 720, 320, 180, 100.0f, camera, 0.0f, 100.0f).Valid
			&& !ComputePixelPerfectFrame(1280, 720, 320, 0, 100.0f, camera, 0.0f, 100.0f).Valid
			&& !ComputePixelPerfectFrame(1280, 720, 320, 180, 0.0f, camera, 0.0f, 100.0f).Valid
			&& !ComputePixelPerfectFrame(1280, 720, 320, 180, 100.0f, camera, 5.0f, 5.0f).Valid,
			"Invalid pixel-perfect inputs must be rejected");
		const glm::vec3 snapped = TomCat::SnapToPixelGrid({ 0.0149f, 0.0151f, 3.0f }, 0.01f);
		Require(Near(snapped.x, 0.01f) && Near(snapped.y, 0.02f) && snapped.z == 3.0f,
			"SnapToPixelGrid must round x/y to the nearest grid line");

		// Component descriptor, validation and round trip.
		RequireDescriptor(TomCat::ComponentIds::PixelPerfectCamera2D,
			"TomCat.PixelPerfectCamera2D", 6);
		auto scene = TomCat::CreateRef<TomCat::Scene>();
		TomCat::Entity entity = scene->CreateEntityWithUUID(
			TomCat::UUID(0x20260000000000f7ULL), "Pixel camera");
		std::string error;
		TomCat::ComponentRegistry& registry = TomCat::ComponentRegistry::Get();
		Require(registry.Add(entity, TomCat::UUID(TomCat::ComponentIds::PixelPerfectCamera2D),
			error), "PixelPerfectCamera2D descriptor add failed");
		const TomCat::ComponentDescriptor* descriptor =
			registry.Find(TomCat::UUID(TomCat::ComponentIds::PixelPerfectCamera2D));
		const auto findProperty = [&](uint64_t id) -> const TomCat::PropertyDescriptor&
		{
			for (const auto& property : descriptor->Properties)
				if (static_cast<uint64_t>(property.PropertyId) == id)
					return property;
			throw std::runtime_error("missing PixelPerfectCamera2D property");
		};
		const auto& width = findProperty(
			TomCat::ComponentIds::PixelPerfectCamera2DProperties::ReferenceWidth);
		Require(!width.Set(entity, TomCat::PropertyValue(uint32_t(0)), error)
			&& !width.Set(entity, TomCat::PropertyValue(uint32_t(9000)), error)
			&& width.Set(entity, TomCat::PropertyValue(uint32_t(480)), error),
			"ReferenceWidth must accept 1-8192 pixels only");
		auto& pixel = entity.GetComponent<TomCat::PixelPerfectCamera2D>();
		pixel.SnapToScreenPixels = true;
		pixel.ReferenceHeight = 270;
		pixel.PixelsPerUnit = 16.0f;
		pixel.LetterboxColor = { 0.1f, 0.2f, 0.3f, 1.0f };

		std::string document;
		Require(TomCat::SceneArchiveCodec::Encode(scene, document, error),
			"Pixel camera scene encode failed");
		const std::vector<uint8_t> bytes(document.begin(), document.end());
		auto decoded = TomCat::CreateRef<TomCat::Scene>();
		Require(TomCat::SceneArchiveCodec::Decode(bytes, decoded, "PixelCamera.tomcat", false),
			"Pixel camera scene decode failed");
		const auto& loaded = decoded->FindEntityByUUID(entity.GetUUID())
			.GetComponent<TomCat::PixelPerfectCamera2D>();
		Require(loaded.Enabled && loaded.SnapToScreenPixels && loaded.ReferenceWidth == 480 && loaded.ReferenceHeight == 270
			&& loaded.PixelsPerUnit == 16.0f && loaded.LetterboxColor == pixel.LetterboxColor,
			"PixelPerfectCamera2D values did not round-trip");
	}

	void TestP0AnimatorAndParticleBaselines()
	{
		// 1. SpriteAnimator baseline contract: parameter type errors, transition order,
		// AnyState, ExitTime exact boundary equivalence (large step vs small steps),
		// Speed=0, Stop freezing clock, and bounded self-loop protection.
		{
			auto makeAnimator = []()
			{
				TomCat::SpriteAnimator anim;
				anim.PlayOnStart = true;
				anim.InitialState = "Idle";

				TomCat::SpriteAnimationClip idle;
				idle.Name = "IdleClip";
				idle.Loop = true;
				idle.Frames = {
					{ TomCat::AssetHandle(101), 0.25f },
					{ TomCat::AssetHandle(102), 0.25f }
				};
				TomCat::SpriteAnimationClip run;
				run.Name = "RunClip";
				run.Loop = true;
				run.Frames = {
					{ TomCat::AssetHandle(201), 0.2f },
					{ TomCat::AssetHandle(202), 0.2f }
				};
				TomCat::SpriteAnimationClip hit;
				hit.Name = "HitClip";
				hit.Loop = false;
				hit.Frames = {
					{ TomCat::AssetHandle(301), 0.1f },
					{ TomCat::AssetHandle(302), 0.1f }
				};
				anim.Clips = { idle, run, hit };
				anim.Parameters = {
					{ "Moving", TomCat::AnimatorParameterType::Bool, false, 0, 0.0f },
					{ "Combo", TomCat::AnimatorParameterType::Int, false, 0, 0.0f },
					{ "Speed", TomCat::AnimatorParameterType::Float, false, 0, 0.0f },
					{ "Hurt", TomCat::AnimatorParameterType::Trigger, false, 0, 0.0f }
				};
				anim.States = {
					{ "Idle", "IdleClip", 1.0f },
					{ "Run", "RunClip", 1.0f },
					{ "Hit", "HitClip", 1.0f }
				};
				// AnyState -> Hit on Hurt trigger (index 0)
				TomCat::AnimatorTransition anyHurt;
				anyHurt.AnyState = true;
				anyHurt.ToState = "Hit";
				anyHurt.ExitTime = -1.0f;
				anyHurt.Conditions = { { "Hurt", TomCat::AnimatorConditionMode::If, 0.0f } };
				// Idle -> Run at ExitTime = 0.5 (0.25s) when Moving == true
				TomCat::AnimatorTransition idleToRun;
				idleToRun.FromState = "Idle";
				idleToRun.ToState = "Run";
				idleToRun.ExitTime = 0.5f;
				idleToRun.Conditions = { { "Moving", TomCat::AnimatorConditionMode::If, 0.0f } };
				// Hit -> Idle at ExitTime = 1.0 (0.2s)
				TomCat::AnimatorTransition hitToIdle;
				hitToIdle.FromState = "Hit";
				hitToIdle.ToState = "Idle";
				hitToIdle.ExitTime = 1.0f;
				anim.Transitions = { anyHurt, idleToRun, hitToIdle };
				return anim;
			};

			// Type error checks
			TomCat::SpriteAnimator anim = makeAnimator();
			TomCat::SpriteRenderer renderer;
			TomCat::SpriteAnimatorRuntime::Initialize(anim, renderer);
			Require(TomCat::SpriteAnimatorRuntime::CurrentState(anim) == "Idle"
				&& renderer.SpriteHandle == TomCat::AssetHandle(101),
				"P0 SpriteAnimator did not initialize to Idle frame 0");
			Require(!TomCat::SpriteAnimatorRuntime::SetBool(anim, "Combo", true)
				&& !TomCat::SpriteAnimatorRuntime::SetInt(anim, "Moving", 1)
				&& !TomCat::SpriteAnimatorRuntime::SetFloat(anim, "Moving", 1.0f)
				&& !TomCat::SpriteAnimatorRuntime::SetTrigger(anim, "Moving")
				&& !TomCat::SpriteAnimatorRuntime::SetBool(anim, "Missing", true),
				"P0 SpriteAnimator accepted invalid parameter type or missing name");

			// Large step vs small steps across ExitTime boundary
			TomCat::SpriteAnimator largeStep = makeAnimator();
			TomCat::SpriteAnimator smallSteps = makeAnimator();
			TomCat::SpriteRenderer rLarge, rSmall;
			TomCat::SpriteAnimatorRuntime::Initialize(largeStep, rLarge);
			TomCat::SpriteAnimatorRuntime::Initialize(smallSteps, rSmall);
			Require(TomCat::SpriteAnimatorRuntime::SetBool(largeStep, "Moving", true)
				&& TomCat::SpriteAnimatorRuntime::SetBool(smallSteps, "Moving", true),
				"P0 SpriteAnimator SetBool failed");
			TomCat::SpriteAnimatorRuntime::Update(largeStep, rLarge, 0.50);
			for (int i = 0; i < 10; ++i)
				TomCat::SpriteAnimatorRuntime::Update(smallSteps, rSmall, 0.05);
			Require(TomCat::SpriteAnimatorRuntime::CurrentState(largeStep) == "Run"
				&& TomCat::SpriteAnimatorRuntime::CurrentState(smallSteps) == "Run"
				&& largeStep.RuntimeFrameIndex == smallSteps.RuntimeFrameIndex
				&& rLarge.SpriteHandle == rSmall.SpriteHandle
				&& std::abs(largeStep.RuntimeStateElapsed - smallSteps.RuntimeStateElapsed) < 1.0e-5,
				"P0 SpriteAnimator large-step and small-step boundary results diverged");

			// Trigger consumed once via AnyState and returns via ExitTime
			Require(TomCat::SpriteAnimatorRuntime::SetTrigger(largeStep, "Hurt"),
				"P0 SpriteAnimator SetTrigger failed");
			TomCat::SpriteAnimatorRuntime::Update(largeStep, rLarge, 0.05);
			Require(TomCat::SpriteAnimatorRuntime::CurrentState(largeStep) == "Hit"
				&& !largeStep.Parameters[3].BoolValue,
				"P0 SpriteAnimator trigger was not consumed on AnyState transition");
			TomCat::SpriteAnimatorRuntime::Update(largeStep, rLarge, 0.20);
			Require(TomCat::SpriteAnimatorRuntime::CurrentState(largeStep) == "Idle",
				"P0 SpriteAnimator did not exit Hit back to Idle at ExitTime");

			// Speed=0 freezes clock; Stop freezes clock and does not auto-restart
			const double frozenElapsed = largeStep.RuntimeStateElapsed;
			largeStep.Speed = 0.0f;
			TomCat::SpriteAnimatorRuntime::Update(largeStep, rLarge, 1.0);
			Require(largeStep.RuntimeStateElapsed == frozenElapsed,
				"P0 SpriteAnimator advanced while Speed == 0");
			largeStep.Speed = 1.0f;
			TomCat::SpriteAnimatorRuntime::Stop(largeStep);
			Require(TomCat::SpriteAnimatorRuntime::SetTrigger(largeStep, "Hurt"),
				"P0 SpriteAnimator SetTrigger while stopped failed");
			TomCat::SpriteAnimatorRuntime::Update(largeStep, rLarge, 1.0);
			Require(!largeStep.RuntimePlaying
				&& TomCat::SpriteAnimatorRuntime::CurrentState(largeStep) == "Idle",
				"P0 SpriteAnimator restarted while Stopped");
		}

		// 2. ParticleSystem2D baseline contract: Stop(clear=false) vs Stop(clear=true),
		// birth-time size capture vs runtime color evaluation, GravityScale=-9.81*scale.
		{
			TomCat::ParticleSystem2D ps = MakeParticleFixture();
			ps.GravityScale = 1.0f;
			ps.Direction = { 1.0f, 0.0f };
			ps.SpreadDegrees = 0.0f;
			ps.StartSpeed = 2.0f;
			ps.StartLifetime = 2.0f;
			ps.EmissionRate = 10.0f;
			ps.StartSize = 1.0f;
			ps.EndSize = 0.2f;
			TomCat::ParticleSystem2DRuntime::Play(ps, true);
			TomCat::ParticleSystem2DRuntime::Update(ps, 0.1f);
			Require(ps.RuntimeParticles.size() == 1,
				"P0 Particle2D did not emit 1 particle at 0.1s");
			ps.StartSize = 5.0f; // birth-captured size must not change
			TomCat::ParticleSystem2DRuntime::Stop(ps, false);
			TomCat::ParticleSystem2DRuntime::Update(ps, 0.5f);
			Require(ps.RuntimeParticles.size() == 1
				&& Near(ps.RuntimeParticles[0].StartSize, 1.0f)
				&& Near(ps.RuntimeParticles[0].Velocity.y, -9.81f * 0.5f, 1.0e-3f),
				"P0 Particle2D Stop(clear=false) or GravityScale/birth-size contract failed");
			TomCat::ParticleSystem2DRuntime::Stop(ps, true);
			Require(ps.RuntimeParticles.empty(),
				"P0 Particle2D Stop(clear=true) did not clear live particles");
		}

		// 3. ParticleSystem3D baseline contract: deterministic LCG across all 5 shapes,
		// Burst once, Drag, EndSpeed factor, WorldSpace rotation without scale,
		// Capacity clamp, and Emitting=false resetting Started/Accumulator/Elapsed.
		{
			for (int32_t shape = 0; shape <= 4; ++shape)
			{
				auto makeScene = [&](int32_t s)
				{
					auto sc = TomCat::CreateRef<TomCat::Scene>();
					TomCat::Entity e = sc->CreateEntity("P3D");
					auto& tr = e.GetComponent<TomCat::Transform>();
					tr._Translation = { 3.0f, 1.0f, -2.0f };
					tr._Scale = { 4.0f, 2.0f, 0.5f }; // non-uniform scale
					auto& p = e.AddComponent<TomCat::ParticleSystem3D>();
					p.Shape = s;
					p.Burst = 5;
					p.Rate = 20.0f;
					p.MaxParticles = 32;
					p.Lifetime = 1.5f;
					p.Speed = 3.0f;
					p.EndSpeed = 0.5f;
					p.Drag = 0.4f;
					p.Radius = 0.5f;
					p.ConeAngle = 30.0f;
					p.SpeedVariance = 0.25f;
					p.LifetimeVariance = 0.1f;
					p.SizeVariance = 0.15f;
					p.AngularVelocity = 90.0f;
					p.WorldSpace = (s % 2 == 1);
					p.Gravity = { 0.0f, -2.0f, 0.0f };
					return std::make_pair(sc, e);
				};
				auto [scA, eA] = makeScene(shape);
				auto [scB, eB] = makeScene(shape);
				scA->OnRuntimeStart();
				scB->OnRuntimeStart();
				for (int i = 0; i < 15; ++i)
				{
					scA->OnRuntimeStep(false);
					scB->OnRuntimeStep(false);
				}
				const auto& rA = eA.GetComponent<TomCat::ParticleSystem3D>().Runtime;
				const auto& rB = eB.GetComponent<TomCat::ParticleSystem3D>().Runtime;
				Require(rA.Live.size() == rB.Live.size() && !rA.Live.empty()
					&& rA.Random == rB.Random && rA.Started,
					"P0 Particle3D deterministic replay diverged");
				for (size_t i = 0; i < rA.Live.size(); ++i)
				{
					Require(Near(rA.Live[i].Position.x, rB.Live[i].Position.x)
						&& Near(rA.Live[i].Position.y, rB.Live[i].Position.y)
						&& Near(rA.Live[i].Position.z, rB.Live[i].Position.z)
						&& Near(rA.Live[i].Velocity.x, rB.Live[i].Velocity.x)
						&& Near(rA.Live[i].Velocity.y, rB.Live[i].Velocity.y)
						&& Near(rA.Live[i].Velocity.z, rB.Live[i].Velocity.z)
						&& Near(rA.Live[i].Age, rB.Live[i].Age)
						&& Near(rA.Live[i].MaxAge, rB.Live[i].MaxAge)
						&& Near(rA.Live[i].SizeScale, rB.Live[i].SizeScale)
						&& Near(rA.Live[i].Rotation, rB.Live[i].Rotation),
						"P0 Particle3D per-particle state diverged");
				}
				// Verify capacity clamp and Emitting=false reset semantics
				auto& pA = eA.GetComponent<TomCat::ParticleSystem3D>();
				pA.MaxParticles = 4;
				scA->OnRuntimeStep(false);
				Require(pA.Runtime.Live.size() <= 4,
					"P0 Particle3D legacy capacity clamp failed");
				pA.Emitting = false;
				scA->OnRuntimeStep(false);
				Require(!pA.Runtime.Started && pA.Runtime.Accumulator == 0.0
					&& pA.Runtime.Elapsed == 0.0f,
					"P0 Particle3D Emitting=false did not reset Started/Accumulator/Elapsed");
				scA->OnRuntimeStop();
				scB->OnRuntimeStop();
			}
		}
	}

	void TestP1AnimatorCoreContracts()
	{
		using namespace TomCat;

		// 1. Sprite target must explicitly reject non-zero transition DurationSeconds.
		{
			AnimatorGraphBuildInput badSprite;
			badSprite.TargetKind = AnimatorTargetKind::Sprite;
			badSprite.InitialStateName = "A";
			badSprite.States = { { "A", "ClipA", 1.0f }, { "B", "ClipB", 1.0f } };
			AnimatorTransition t;
			t.FromState = "A";
			t.ToState = "B";
			t.ExitTime = 1.0f;
			t.DurationSeconds = 0.2f;
			badSprite.Transitions = { t };
			CompiledAnimatorGraph compiled;
			std::string error;
			Require(!CompiledAnimatorGraph::Compile(badSprite, compiled, error)
				&& !error.empty(),
				"P1 Sprite target did not reject non-zero DurationSeconds");
		}

		// 2. Trigger must NOT be consumed when destination state's motion is unplayable.
		{
			AnimatorGraphBuildInput input;
			input.TargetKind = AnimatorTargetKind::Sprite;
			input.InitialStateName = "A";
			input.Parameters = { { "Go", AnimatorParameterType::Trigger, false, 0, 0.0f } };
			input.States = { { "A", "GoodClip", 1.0f }, { "B", "BrokenClip", 1.0f } };
			AnimatorTransition t;
			t.FromState = "A";
			t.ToState = "B";
			t.Conditions = { { "Go", AnimatorConditionMode::If, 0.0f } };
			input.Transitions = { t };

			auto graph = CreateRef<CompiledAnimatorGraph>();
			std::string error;
			Require(CompiledAnimatorGraph::Compile(input, *graph, error),
				"P1 graph compile failed");
			auto query = [](const AnimatorMotionRef& m) -> AnimatorMotionMetrics
			{
				if (m.Name == "GoodClip") return { true, 1.0, true, 0 };
				return { false, 0.0, true, CompiledAnimatorGraph::InvalidIndex };
			};
			AnimatorGraphInstance inst;
			AnimatorCore::BindGraph(inst, graph);
			AnimatorCore::Initialize(inst, true, true, {}, AnimatorLoopOverride::Inherit, query);
			Require(AnimatorCore::SetTrigger(inst, "Go"), "P1 SetTrigger failed");
			AnimatorCore::Tick(inst, 0.1, 1.0f, AnimatorLoopOverride::Inherit, query);
			bool triggerStillArmed = false;
			Require(AnimatorCore::CurrentStateName(inst) == "A"
				&& AnimatorCore::GetBool(inst, "Go", triggerStillArmed) && triggerStillArmed,
				"P1 Trigger was erroneously consumed on unplayable transition target");
		}

		// 3. Skeletal target: non-interruptible transition blend, simulation-time blend duration,
		// pending trigger preserved until blend finishes, and shared graph instance isolation.
		{
			AnimatorGraphBuildInput input;
			input.TargetKind = AnimatorTargetKind::Skeletal;
			input.InitialStateName = "Idle";
			input.Parameters = {
				{ "Attack", AnimatorParameterType::Trigger, false, 0, 0.0f, 101 },
				{ "Dodge", AnimatorParameterType::Trigger, false, 0, 0.0f, 102 }
			};
			input.States = {
				{ "Idle", "Idle", 1.0f, 1 },
				{ "Attack", "Attack", 2.0f, 2 },
				{ "Dodge", "Dodge", 1.0f, 3 }
			};
			AnimatorTransition t1;
			t1.FromState = "Idle"; t1.ToState = "Attack"; t1.DurationSeconds = 0.2f; t1.Order = 0;
			t1.Conditions = { { "Attack", AnimatorConditionMode::If, 0.0f } };
			AnimatorTransition t2;
			t2.AnyState = true; t2.ToState = "Dodge"; t2.DurationSeconds = 0.1f; t2.Order = 1;
			t2.Conditions = { { "Dodge", AnimatorConditionMode::If, 0.0f } };
			input.Transitions = { t1, t2 };

			auto graph = CreateRef<CompiledAnimatorGraph>();
			std::string error;
			Require(CompiledAnimatorGraph::Compile(input, *graph, error),
				"P1 Skeletal graph compile failed");
			auto query = [](const AnimatorMotionRef& m) -> AnimatorMotionMetrics
			{
				if (m.Name == "Idle") return { true, 1.0, true, 0 };
				if (m.Name == "Attack") return { true, 1.0, false, 1 };
				if (m.Name == "Dodge") return { true, 0.5, false, 2 };
				return {};
			};

			AnimatorGraphInstance instA, instB;
			AnimatorCore::BindGraph(instA, graph);
			AnimatorCore::BindGraph(instB, graph);
			AnimatorCore::Initialize(instA, true, true, {}, AnimatorLoopOverride::Inherit, query);
			AnimatorCore::Initialize(instB, true, true, {}, AnimatorLoopOverride::Inherit, query);

			Require(AnimatorCore::SetTrigger(instA, "Attack"), "P1 Attack trigger failed");
			// Instance speed = 2.0: blend duration 0.2s must still take 0.2 simulation seconds!
			AnimatorCore::Tick(instA, 0.1, 2.0f, AnimatorLoopOverride::Inherit, query);
			AnimatorCore::Tick(instB, 0.1, 1.0f, AnimatorLoopOverride::Inherit, query);
			Require(AnimatorCore::CurrentStateName(instA) == "Attack"
				&& instA.TransitionActive
				&& Near(static_cast<float>(instA.TransitionBlendElapsed), 0.1f)
				&& AnimatorCore::CurrentStateName(instB) == "Idle"
				&& !instB.TransitionActive,
				"P1 Skeletal blend timing or shared-graph instance isolation failed");

			// Set Dodge during active blend: must NOT interrupt blend; trigger stays armed.
			Require(AnimatorCore::SetTrigger(instA, "Dodge"), "P1 Dodge trigger failed");
			AnimatorCore::Tick(instA, 0.05, 2.0f, AnimatorLoopOverride::Inherit, query);
			bool dodgeArmed = false;
			Require(AnimatorCore::CurrentStateName(instA) == "Attack"
				&& instA.TransitionActive
				&& AnimatorCore::GetBool(instA, "Dodge", dodgeArmed) && dodgeArmed,
				"P1 Active skeletal transition was interrupted before completion");

			// Finish blend (0.05s left) + 0.02s into post-blend: Dodge now fires!
			AnimatorCore::Tick(instA, 0.07, 2.0f, AnimatorLoopOverride::Inherit, query);
			Require(AnimatorCore::CurrentStateName(instA) == "Dodge"
				&& AnimatorCore::GetBool(instA, "Dodge", dodgeArmed) && !dodgeArmed,
				"P1 Pending trigger did not fire after blend finished");

			// Pause vs Resume vs Restart + Epoch
			const double pausedTime = instA.Clock.CumulativeSeconds;
			const uint64_t epochBefore = instA.Clock.RestartEpoch;
			AnimatorCore::Pause(instA);
			AnimatorCore::Tick(instA, 0.5, 1.0f, AnimatorLoopOverride::Inherit, query);
			Require(instA.Paused && instA.Clock.CumulativeSeconds == pausedTime,
				"P1 Pause did not freeze clock");
			AnimatorCore::Resume(instA);
			AnimatorCore::Tick(instA, 0.05, 1.0f, AnimatorLoopOverride::Inherit, query);
			Require(!instA.Paused && instA.Clock.CumulativeSeconds > pausedTime,
				"P1 Resume did not continue clock");
			Require(AnimatorCore::Restart(instA, {}, AnimatorLoopOverride::Inherit, query)
				&& AnimatorCore::CurrentStateName(instA) == "Idle"
				&& instA.Clock.RestartEpoch > epochBefore,
				"P1 Restart did not reset to InitialState and increment RestartEpoch");

			// Hot-reload ReconcileGraph: preserved stateId keeps progress; deleted stateId falls back.
			AnimatorCore::Tick(instA, 0.25, 1.0f, AnimatorLoopOverride::Inherit, query);
			AnimatorGraphBuildInput v2 = input;
			v2.InitialStateId = 1;
			v2.States[0].Name = "IdleRenamed"; // Same Id = 1!
			auto graphV2 = CreateRef<CompiledAnimatorGraph>();
			Require(CompiledAnimatorGraph::Compile(v2, *graphV2, error), "P1 v2 compile failed");
			AnimatorCore::ReconcileGraph(instA, graphV2, AnimatorLoopOverride::Inherit, query);
			Require(AnimatorCore::CurrentStateName(instA) == "IdleRenamed"
				&& Near(static_cast<float>(instA.Clock.CumulativeSeconds), 0.25f),
				"P1 Hot-reload did not preserve renamed state by StateId");

			AnimatorGraphBuildInput v3;
			v3.TargetKind = AnimatorTargetKind::Skeletal;
			v3.InitialStateId = 3;
			v3.States = { { "Dodge", "Dodge", 1.0f, 3 } };
			auto graphV3 = CreateRef<CompiledAnimatorGraph>();
			Require(CompiledAnimatorGraph::Compile(v3, *graphV3, error), "P1 v3 compile failed");
			AnimatorCore::ReconcileGraph(instA, graphV3, AnimatorLoopOverride::Inherit, query);
			Require(AnimatorCore::CurrentStateName(instA) == "Dodge" && !instA.LastDiagnostic.empty(),
				"P1 Hot-reload did not fall back to InitialState when state was deleted");
		}

		// 4. Bounded transition loop protection (64 limit + diagnostic).
		{
			AnimatorGraphBuildInput loopInput;
			loopInput.TargetKind = AnimatorTargetKind::Sprite;
			loopInput.InitialStateName = "A";
			loopInput.States = { { "A", "Clip", 1.0f }, { "B", "Clip", 1.0f } };
			AnimatorTransition ab, ba;
			ab.FromState = "A"; ab.ToState = "B"; ab.ExitTime = 0.0f;
			ba.FromState = "B"; ba.ToState = "A"; ba.ExitTime = 0.0f;
			loopInput.Transitions = { ab, ba };
			auto graph = CreateRef<CompiledAnimatorGraph>();
			std::string error;
			Require(CompiledAnimatorGraph::Compile(loopInput, *graph, error), "P1 loop compile failed");
			auto query = [](const AnimatorMotionRef&) -> AnimatorMotionMetrics { return { true, 1.0, true, 0 }; };
			AnimatorGraphInstance inst;
			AnimatorCore::BindGraph(inst, graph);
			AnimatorCore::Initialize(inst, true, true, {}, AnimatorLoopOverride::Inherit, query);
			AnimatorCore::Tick(inst, 0.1, 1.0f, AnimatorLoopOverride::Inherit, query);
			Require(inst.TransitionLoopLimitHit
				&& inst.LastTickTransitionCount == CompiledAnimatorGraph::MaxTransitionsPerTick,
				"P1 Bounded transition loop limit did not trigger diagnostic");
		}
	}

	void TestP3ParticleCoreContracts()
	{
		using namespace TomCat;

		// 1. Validated capability matrix
		{
			std::string reason;
			Require(ParticleCore::IsSupportedCombination(ParticleDimension::XY, ParticleSimulationSpace::Local, ParticleRenderMode::Sprite)
				&& ParticleCore::IsSupportedCombination(ParticleDimension::XY, ParticleSimulationSpace::World, ParticleRenderMode::Sprite)
				&& ParticleCore::IsSupportedCombination(ParticleDimension::XYZ, ParticleSimulationSpace::Local, ParticleRenderMode::Billboard)
				&& ParticleCore::IsSupportedCombination(ParticleDimension::XYZ, ParticleSimulationSpace::World, ParticleRenderMode::StretchedBillboard)
				&& ParticleCore::IsSupportedCombination(ParticleDimension::XYZ, ParticleSimulationSpace::Local, ParticleRenderMode::Mesh),
				"P3 Valid particle combinations were rejected");
			Require(!ParticleCore::IsSupportedCombination(ParticleDimension::XY, ParticleSimulationSpace::Local, ParticleRenderMode::Billboard, &reason)
				&& !reason.empty()
				&& !ParticleCore::IsSupportedCombination(ParticleDimension::XYZ, ParticleSimulationSpace::Local, ParticleRenderMode::Sprite, &reason),
				"P3 Unsupported cross combinations were not rejected");
		}

		// 2. Explicit playback controls: Play, Pause, Resume, StopEmitting, StopAndClear, Restart + Burst once
		{
			ParticleSystemConfig cfg;
			cfg.Dimension = ParticleDimension::XY;
			cfg.SimulationSpace = ParticleSimulationSpace::Local;
			cfg.RenderMode = ParticleRenderMode::Sprite;
			cfg.SemanticPolicy = ParticleSemanticPolicy::Unified;
			cfg.PlayOnStart = true;
			cfg.Loop = true;
			cfg.Duration = 0.5f;
			cfg.Capacity = 32;
			cfg.Lifetime = 2.0f;
			cfg.StartSpeed = 2.0f;
			cfg.EmissionRate = 10.0f;
			cfg.BurstCount = 5;
			cfg.Seed = 42;

			ParticleRuntimeState st;
			ParticleCore::Initialize(st, cfg);
			ParticleCore::Tick(st, cfg, 0.1f);
			Require(st.IsPlaying() && st.IsEmitting() && st.IsAlive() && !st.IsPaused()
				&& st.LiveCount() == 6, // 5 burst + 1 rate
				"P3 Initial burst + rate emission count mismatch");

			// Loop wrap must NOT repeat Burst
			for (int i = 0; i < 6; ++i)
				ParticleCore::Tick(st, cfg, 0.1f);
			Require(st.LiveCount() == 12, // 5 burst + 7 rate ticks (0.7s total)
				"P3 Looping unexpectedly repeated Burst");

			// Pause freezes both emission and live particle movement
			const glm::vec2 posBeforePause = st.PlaneParticles[0].Position;
			ParticleCore::Pause(st);
			ParticleCore::Tick(st, cfg, 0.2f);
			Require(st.IsPaused() && !st.IsPlaying() && !st.IsEmitting() && st.IsAlive()
				&& Near(st.PlaneParticles[0].Position, posBeforePause) && st.LiveCount() == 12,
				"P3 Pause did not freeze simulation");

			// Resume continues simulation
			ParticleCore::Resume(st);
			ParticleCore::Tick(st, cfg, 0.1f);
			Require(st.IsPlaying() && st.IsEmitting() && st.LiveCount() == 13
				&& !Near(st.PlaneParticles[0].Position, posBeforePause),
				"P3 Resume did not continue simulation");

			// StopEmitting stops emission while live particles keep simulating
			const glm::vec2 posBeforeStopEmit = st.PlaneParticles[0].Position;
			ParticleCore::StopEmitting(st);
			ParticleCore::Tick(st, cfg, 0.1f);
			Require(!st.IsEmitting() && st.IsAlive() && st.LiveCount() == 13
				&& !Near(st.PlaneParticles[0].Position, posBeforeStopEmit),
				"P3 StopEmitting stopped live simulation or kept emitting");

			// Capacity decrease in Unified retains live particles until death and pauses new emission
			cfg.Capacity = 4;
			ParticleCore::Play(st, cfg);
			ParticleCore::Tick(st, cfg, 0.1f);
			Require(st.LiveCount() == 13,
				"P3 Unified capacity decrease truncated live particles instead of waiting for death");

			// StopAndClear clears immediately
			ParticleCore::StopAndClear(st);
			Require(!st.IsPlaying() && !st.IsEmitting() && !st.IsAlive() && st.LiveCount() == 0,
				"P3 StopAndClear did not clear state");

			// Restart resets deterministic seed & re-enables Burst once
			cfg.Capacity = 32;
			ParticleCore::Restart(st, cfg);
			ParticleCore::Tick(st, cfg, 0.1f);
			Require(st.LiveCount() == 6 && st.IsEmitting(),
				"P3 Restart did not re-enable Burst");
		}

		// 3. XY + World space capability: transforms birth position & scale-free velocity,
		// and Dimension/Space switch sets RestartRequired without corrupting live coordinates.
		{
			ParticleSystemConfig cfg;
			cfg.Dimension = ParticleDimension::XY;
			cfg.SimulationSpace = ParticleSimulationSpace::World;
			cfg.RenderMode = ParticleRenderMode::Sprite;
			cfg.SemanticPolicy = ParticleSemanticPolicy::Unified;
			cfg.DirectionXY = { 1.0f, 0.0f };
			cfg.SpreadDegrees = 0.0f;
			cfg.StartSpeed = 2.0f;
			cfg.Gravity = { 0.0f, 0.0f, 0.0f };
			cfg.EmissionRate = 10.0f;
			cfg.Lifetime = 2.0f;

			glm::mat4 world = glm::translate(glm::mat4(1.0f), glm::vec3(10.0f, 5.0f, 0.0f))
				* glm::rotate(glm::mat4(1.0f), glm::half_pi<float>(), glm::vec3(0.0f, 0.0f, 1.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(3.0f, 0.5f, 1.0f)); // non-uniform scale
			ParticleRuntimeState st;
			ParticleCore::Initialize(st, cfg);
			ParticleCore::Tick(st, cfg, 0.1f, &world);
			Require(st.LiveCount() == 1
				&& Near(st.PlaneParticles[0].Position, glm::vec2(10.0f, 5.0f), 1.0e-3f)
				&& Near(st.PlaneParticles[0].Velocity, glm::vec2(0.0f, 2.0f), 1.0e-3f),
				"P3 XY World space birth position or scale-free rotated velocity mismatch");

			// Changing SimulationSpace without Restart must flag RestartRequired and not reinterpret live particles
			cfg.SimulationSpace = ParticleSimulationSpace::Local;
			ParticleCore::Tick(st, cfg, 0.1f, &world);
			Require(st.RestartRequired && Near(st.PlaneParticles[0].Position, glm::vec2(10.0f, 5.0f), 1.0e-3f),
				"P3 Changing SimulationSpace did not require Restart");
		}
	}

static void BenchmarkCinematics()
{
	using namespace TomCat;
	BlendTree1D tree;
	tree.ParameterYId=2;
	for (int i=0;i<9;++i) tree.Children.push_back({uint64_t(i+1),float(i%3),0,AssetHandle(0),"Take",float(i/3)});
	for (int actors : {1,50,200}) for (int clips : {10,1000})
	{
		TimelineAsset::Track track;
		for (int i=0;i<clips;++i) track.Clips.push_back({uint64_t(i+1),i*1000,1000});
		double result=0;
		std::vector<double> times;
		for (int frame=0;frame<550;++frame)
		{
			auto start=std::chrono::steady_clock::now();
			for (int i=0;i<actors;++i)
			{
				auto range=track.At(((frame*71+i*43)%clips)*1000+100);
				auto w=tree.EvaluateWeights(float(range.A->Id%23)*.1f,float((frame+i)%21)*.1f);
				result+=w[(frame+i)%9];
			}
			auto end=std::chrono::steady_clock::now();
			if (frame>=50) times.push_back(std::chrono::duration<double,std::micro>(end-start).count());
		}
		std::sort(times.begin(),times.end());
		Require(result>0,"Benchmark did not sample");
		std::cout<<"Cinematic CPU lookup + 9-point weights actors="<<actors<<" clips="<<clips
			<<" p50_us="<<times[249]<<" p95_us="<<times[474]<<" p99_us="<<times[494]<<" checksum="<<result<<std::endl;
	}
}

#include "TomCat/Scene/PoseSolver.h"
#include "TomCat/Renderer/Model.h"

static void BenchmarkMontage()
{
	using namespace TomCat;
	SkeletonArtifact rig;
	rig.Bones.resize(64);
	for (int i=0;i<64;++i) rig.Bones[i].Parent=i-1;
	auto& clip=rig.Clips.emplace_back();
	clip.Name="Swing"; clip.Duration=1;
	for (unsigned i=0;i<64;++i)
	{
		auto& track=clip.Tracks.emplace_back();
		track.Bone=i;
		track.Rotation={{0,glm::quat(1,0,0,0)},{1,glm::angleAxis(.2f,glm::vec3(0,1,0))}};
	}
	auto model=Model::CreateSkeletonOnly(std::move(rig));
	AnimationMontage a;
	a.Segments={{1,AssetHandle(1),0,60000}};
	a.Sections={{1,"Loop",0,1}};
	a.Notifies={{1,1,"Hit",12000,6000}};
	auto p=CreateRef<MontageProgram>();
	std::string error;
	Require(p->Compile(a,error),"Benchmark compile");
	auto binding=CreateRef<MontageBinding>();
	binding->Program=p; binding->Implicit=true; binding->Clips={0};
	binding->ProjectGeneration=AssetManager::Get().GetProjectGeneration();
	binding->MeshRevision=AssetManager::Get().GetAssetImportRevision(AssetHandle(0));
	for (int i=1;i<64;++i) binding->Mask.push_back(uint16_t(i));
	for (int count:{1,32,128})
	{
		auto scene=CreateRef<Scene>();
		std::vector<Entity> actors;
		for (int i=0;i<count;++i)
		{
			auto e=scene->CreateEntity("Actor");
			auto& sm=e.AddComponent<SkinnedMeshComponent>();
			sm.Model=model; sm.ResolvedHandle=sm.MeshHandle; sm.ResolvedPrimitive=sm.PrimitiveType; sm.ImportRevision=0;
			auto& anim=e.AddComponent<AnimatorComponent>();
			anim.AlwaysUpdate=true; anim.BindingKind=AnimatorTargetKind::Skeletal;
			anim.DefaultMotion={AnimatorMotionKind::SkeletalClipName,AssetHandle(0),"Swing"};
			actors.push_back(e);
		}
		Require(scene->OnRuntimeStart(),"Benchmark scene");
		for (int mode:{0,1})
		{
			if (mode) for (auto e:actors)
			{
				auto& m=e.GetComponent<AnimatorComponent>().Runtime.Montage;
				m=CreateRef<MontagePlayer>();
				m->Play(binding,"",0,1);
			}
			std::vector<double> samples;
			for (int i=0;i<360;++i)
			{
				auto begin=std::chrono::steady_clock::now();
				scene->OnRuntimeStep(false);
				if (i>=60) samples.push_back(std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count());
			}
			for (auto e:actors)
			{
				auto& rt=e.GetComponent<AnimatorComponent>().Runtime;
				Require(rt.PoseEvaluations>=360 && (!mode || (rt.Montage->Instance && rt.Montage->Buffer.size()==64)),
					"Benchmark actor skipped");
			}
			std::sort(samples.begin(),samples.end());
			std::cout<<"actors="<<count<<" montage="<<mode<<" fixed-step us median="<<samples[150]<<" p95="<<samples[284]<<'\n';
		}
		scene->OnRuntimeStop();
	}
}

static void TestMontage(TomCat::AnimatorControllerAsset controller)
{
	using namespace TomCat;
	using K=MontageProgram::Kind;
	using R=MontagePlayer::Reason;
	AnimationMontage a,copy;
	a.BlendIn=a.BlendOut=0;
	a.Segments={{1,AssetHandle(90),0,36000},{2,AssetHandle(90),0,36000},{3,AssetHandle(90),36000,54000}};
	a.Sections={{1,"A1",0,3},{2,"A2",36000,3},{3,"Recover",72000,0}};
	a.Notifies={{1,1,"Swing",9600},{2,1,"Hit",10800,7200},{3,1,"Combo",19200,10800},
		{4,2,"Swing",9600},{5,2,"Hit",10800,7200}};
	std::string error,text;
	Require(a.Encode(text,error) && AnimationMontage::Decode(text,copy,error),"Montage roundtrip");
	int refs=0;
	Require(copy.VisitAssetReferences([&](const auto& ref){
		++refs; return ref.ExpectedType==AssetType::SkeletalClip && uint64_t(ref.Handle)==90;
	}) && refs==3,"Incomplete montage dependencies");
	copy.Notifies.front().Duration=36000;
	Require(!copy.Validate(error),"Window crossing section accepted");
	copy=a; copy.Segments[0].Rate=std::numeric_limits<double>::infinity();
	Require(!copy.Validate(error),"Invalid rate accepted");
	copy=a; copy.Sections[0].Next=99;
	Require(!copy.Validate(error),"Dangling route accepted");
	auto bind=[](const AnimationMontage& asset){
		auto b=CreateRef<MontageBinding>();
		auto p=CreateRef<MontageProgram>();
		std::string issue;
		Require(p->Compile(asset,issue),"Montage compile failed");
		b->Program=p; b->Clips={0,0,0}; b->Mask={1};
		return b;
	};
	auto b=bind(a);
	for (int ms=0; ms<600; ++ms)
	{
		MontagePlayer m;
		m.Listening=true;
		auto id=m.Play(b,"",1,1);
		m.AdvanceTicks(ms*60);
		bool chain=ms>=320 && ms<500;
		Require(m.Next(id,"A1","A2","Combo")==chain,"Combo inclusive/exclusive window");
		Require(!m.Play(b,"",0,1) && !m.Play(b,"Bad",2,1) && m.Instance==id,"Rejected play lost current instance");
		m.AdvanceTicks(42000-ms*60);
		Require(m.Section().Id==(chain ? 2 : 3) && m.Time==6000,"Section skip or residual time incorrect");
		m.AdvanceTicks(48000);
		Require(!m.Instance && m.Windows.empty() && m.Events.size()==(chain ? 9 : 6) &&
			m.Events.back().Exit==R::Completed,"Duplicate or lost events");
		auto next=m.Play(b,"A1",1,1);
		Require(!m.Stop(id) && !m.Jump(id,"A2") && !m.Next(id,"A1","A2"),"Stale handle accepted");
		m.AdvanceTicks(ms*60);
		auto open=m.Windows.size(), events=m.Events.size();
		Require(m.Stop(next) && !m.Stop(next) && m.Events.size()==events+open+1 &&
			m.Events.back().Type==K::Ended && m.Events.back().Exit==R::Stopped,"Stop must close windows once");
	}
	MontagePlayer x,y;
	x.Listening=true;
	auto xid=x.Play(b,"",0,1);
	y.Play(b,"",0,1);
	x.AdvanceTicks(14400);
	Require(x.Jump(xid,"A2") && x.Events.back().Type==K::End && x.Events.back().Exit==R::Jumped,"Jump cleanup");
	x.AdvanceTicks(14400);
	Require(x.Play(b,"",1,1) && x.Events.back().Exit==R::Interrupted && !y.Time,"Interruption/isolation");
	copy=a; copy.Sections[0].Next=1;
	copy.Notifies.push_back({6,1,"Zero",0});
	copy.Notifies.push_back({7,1,"Edge",18000,3000});
	auto loop=bind(copy);
	x.Events.clear();
	x.Play(loop,"",1,2);
	x.Advance(.75);
	Require(x.Iteration==3 && x.Time==18000 && x.Events.back().Type==K::Begin &&
		x.Events[x.Events.size()-2].Type==K::End,"Loop or same-tick ordering");
	x.AdvanceTicks(36000*66);
	Require(!x.Instance && x.Events.back().Exit==R::Invalidated,"Excessive loop guard");

	controller.Version=5;
	controller.PoseNodes.resize(3);
	auto& nodes=controller.PoseNodes;
	nodes[0].Id=1;
	nodes[1].Id=2; nodes[1].Op=PoseOp::Slot; nodes[1].A=1; nodes[1].SlotKey="FullBody";
	nodes[2].Id=3; nodes[2].Op=PoseOp::Output; nodes[2].A=2;
	AnimatorControllerAsset decoded;
	Require(int(PoseOp::Output)==10 && AnimatorControllerAssetCodec::Encode(controller,text,error)
		&& AnimatorControllerAssetCodec::Decode(text,decoded,error) &&
		decoded.PoseNodes.at(1).SlotKey=="FullBody","Slot roundtrip");
	auto duplicate=nodes[1]; duplicate.Id=4; duplicate.A=2; nodes[2].A=4; nodes.push_back(duplicate);
	Require(!AnimatorControllerAssetCodec::Validate(controller,error),"Duplicate slots accepted");
	SkeletonArtifact rig;
	rig.Bones.resize(3);
	rig.Clips.resize(1);
	rig.Clips[0].Duration=1;
	auto& track=rig.Clips[0].Tracks.emplace_back();
	track.Bone=1; track.Position={{0,{1,0,0}},{1,{3,0,0}}};
	std::vector<BonePose> pose(3);
	pose[0].Translation.x=8; pose[2].Translation.x=7;
	y.Advance(.25);
	y.Apply(rig,pose,0,"Other");
	Require(Near(pose[1].Translation.x,0.f),"Wrong slot applied");
	y.Apply(rig,pose,0,"FullBody");
	Require(Near(pose[1].Translation.x,1.5f) && pose[0].Translation.x==8 && pose[2].Translation.x==7,"Mask leaked");
	y.Stop(y.Instance,R::Stopped,6000);
	y.AdvanceTicks(3000);
	pose[1].Translation.x=0;
	y.Apply(rig,pose,0,"FullBody");
	Require(Near(pose[1].Translation.x,.75f),"Fade out");
	y.AdvanceTicks(3000);
	Require(!y.Tail.Binding,"Tail retained");
	std::cout<<"Montage regression: PASS (1200 timing cases, routing, masks, fades, codec, slots)\n";
}

static void TestPoseGraph(TomCat::AnimatorControllerAsset controller)
{
	using namespace TomCat;
	std::string text,error;
	controller.Version=4;
	auto& nodes=controller.PoseNodes;
	nodes.resize(4);
	for (int i=0;i<4;++i) nodes[i].Id=i+1;
	nodes[1].Op=PoseOp::Clip; nodes[1].Clip="Run";
	nodes[2].Op=PoseOp::Additive; nodes[2].A=1; nodes[2].B=2; nodes[2].Bone="Hips/Spine";
	nodes[3].Op=PoseOp::Output; nodes[3].A=3;
	AnimatorControllerAsset copy;
	Require(AnimatorControllerAssetCodec::Encode(controller,text,error) &&
		AnimatorControllerAssetCodec::Decode(text,copy,error) && copy.PoseNodes.at(2).Bone=="Hips/Spine","Pose v4 round trip");
	{
		auto layered=controller;
		layered.States.push_back({"Aim",AssetHandle(0),1,100,AnimatorMotionKind::SkeletalClipName,"Aim"});
		auto& source=layered.PoseNodes[1];
		source.Op=PoseOp::StateMachine;
		source.Clip.clear();
		source.EntryState=100;
		Require(AnimatorControllerAssetCodec::Encode(layered,text,error) &&
			AnimatorControllerAssetCodec::Decode(text,copy,error) && copy.PoseNodes[1].EntryState==100,
			"Independent layer entry round trip");
		auto graph=CreateRef<CompiledAnimatorGraph>();
		Require(CompiledAnimatorGraph::Compile(copy.BuildGraph(1),*graph,error),"Layer compile");
		AnimatorGraphInstance base,overlay;
		auto query=[](const AnimatorMotionRef&) { return AnimatorMotionMetrics{true,1.0,true,0}; };
		const auto loop=AnimatorLoopOverride::Inherit;
		AnimatorCore::BindGraph(base,graph);
		AnimatorCore::Initialize(base,true,true,{},loop,query);
		AnimatorCore::TickLayer(overlay,base,100,.25f,2,loop,query);
		Require(AnimatorCore::CurrentStateName(overlay)=="Aim" && overlay.Clock.LoopTime==.5 &&
			AnimatorCore::CurrentStateName(base)=="Locomotion" && base.Clock.LoopTime==0,
			"Layer playback must not advance the base clock");
		AnimatorCore::Pause(base);
		AnimatorCore::TickLayer(overlay,base,100,.1f,1,loop,query);
		Require(overlay.Clock.LoopTime==.5,"Paused layer advanced");
		source.EntryState=999;
		Require(!AnimatorControllerAssetCodec::Validate(layered,error),"Unknown layer entry accepted");
	}
	nodes[2].AvatarMask={{"Spine",0.75f},{"Hand",0.f}};
	nodes[2].WeightCurve={{0,0},{0.5f,1,LayerWeightKey::Mode::Hold},{1,0}};
	Require(AnimatorControllerAssetCodec::Encode(controller,text,error) &&
		AnimatorControllerAssetCodec::Decode(text,copy,error) &&
		copy.PoseNodes.at(2).AvatarMask.at(1).Weight==0 &&
		copy.PoseNodes.at(2).EvaluateWeight(.25f)==.5f &&
		copy.PoseNodes.at(2).EvaluateWeight(.75f)==1, "Layer mask / curve round trip");
	nodes[2].WeightCurve.back().Phase=.5f;
	Require(!AnimatorControllerAssetCodec::Validate(controller,error),"Duplicate phase accepted");
	nodes[2].WeightCurve.clear();
	nodes[2].AvatarMask.back().Bone="Spine";
	Require(!AnimatorControllerAssetCodec::Validate(controller,error),"Duplicate mask accepted");
	nodes[2].AvatarMask.clear();
	nodes[2].A=3;
	Require(!AnimatorControllerAssetCodec::Validate(controller,error),"Pose cycle accepted");
	nodes[2].A=1; nodes[2].Parameter=1234;
	Require(!AnimatorControllerAssetCodec::Validate(controller,error),"Unbound float port accepted");
	nodes[2].Parameter=0; nodes[2].A=2; nodes[2].B=1; nodes[2].ReferenceTime=0;
	Require(!AnimatorControllerAssetCodec::Validate(controller,error),"Untimed reference source accepted");
	nodes[2].Op=PoseOp::OneShot;
	Require(!AnimatorControllerAssetCodec::Validate(controller,error),"Untimed one-shot source accepted");
	SkeletonArtifact rig;
	rig.Bones.resize(3);
	rig.Bones[0].Name="Hips"; rig.Bones[1].Name="Spine"; rig.Bones[2].Name="Hand";
	rig.Bones[1].Parent=0; rig.Bones[2].Parent=1;
	{
		auto source=rig;
		auto& tracks=source.Clips.emplace_back().Tracks;
		auto& translate=tracks.emplace_back();
		translate.Bone=1;
		translate.Position={{0,{1,0,3}},{1,{4,0,9}}};
		auto& turn=tracks.emplace_back();
		turn.Bone=1;
		turn.Rotation={{0,{1,0,0,0}},{1,glm::angleAxis(1.1f,glm::vec3(0,1,0))}};
		auto dest=rig;
		std::swap(dest.Bones[2].Name,dest.Bones[1].Name);
		dest.Bones[2].Rest.Scale=glm::vec3(2);
		auto check=[](const BonePose& a,const BonePose& b) {
			Require(a.Translation==b.Translation && a.Rotation==b.Rotation && a.Scale==b.Scale,
				"Local extraction must equal full pose sampling");
		};
		for(float t : {0.f,.33f,1.f}) {
			std::vector<BonePose> whole;
			source.Sample(0,t,whole);
			check(SampleLocalBone(source,1,nullptr,0,t),whole[1]);
			dest.SampleFrom(source,0,t,whole);
			check(SampleLocalBone(dest,2,&source,0,t),whole[2]);
			check(SampleLocalBone(dest,1,&source,0,t),whole[1]);
		}
	}
	Require(PoseSolver::Resolve(rig,"Hips/Spine")==1 && PoseSolver::Resolve(rig,"Wrong/Spine")==-1,"Mask path mismatch");
	PoseSolver::Pose pose(3);
	Require(std::abs(PoseSolver::HipDrop({0,2,0},{0,1,0},{0,0,0},{0,-.2f,0})-.2f)<1e-5f &&
		PoseSolver::HipDrop({0,2,0},{0,1,0},{0,0,0},{4,0,0})==0,"Foot reach changed pelvis incorrectly");
	pose[1].Translation=pose[2].Translation={1,0,0};
	for (glm::vec3 target : {glm::vec3(1,1,0),glm::vec3(5,0,0),glm::vec3(-1,0,0)})
	{
		Require(PoseSolver::TwoBone(rig,pose,0,1,2,target,{0,0,1},1),"IK chain rejected");
		auto result=PoseSolver::Global(rig,pose,2);
		Require(glm::distance(result.Translation,glm::length(target)>2 ? glm::normalize(target)*2.f : target)<.002f,"IK residual");
	}
	BonePose dst,src,ref;
	src.Translation={2,4,6}; src.Scale={3,3,3};
	Require(PoseSolver::Layer(dst,src,&ref,.5f) && dst.Translation==glm::vec3(1,2,3) && dst.Scale==glm::vec3(2),"Additive weights");
	ref.Scale.x=0;
	Require(!PoseSolver::Layer(dst,src,&ref,1),"Zero reference accepted");
	pose[0]={};
	Require(PoseSolver::Aim(rig,pose,0,{0,0,1},{1,0,0},.35f,.3f,1) &&
		Near((pose[0].Rotation*glm::vec3(0,0,1)).x,std::sin(.35f)),"Aim limit");

	// Verify CompiledAnimatorGraph contiguous Pose Graph compilation & direct TRS matrix equivalence.
	{
		AnimatorControllerAsset validCtrl = copy;
		auto compiled = CreateRef<CompiledAnimatorGraph>();
		Require(CompiledAnimatorGraph::Compile(validCtrl.BuildGraph(1), *compiled, error), "Compiled Pose Graph failed");
		Require(compiled->CompiledPoseProgram.size() == compiled->PoseProgram.size() && compiled->CompiledPoseProgram.size() == 4,
			"CompiledPoseProgram size mismatch");
		Require(compiled->CompiledPoseProgram[2].InputA >= 0 && compiled->CompiledPoseProgram[2].InputB >= 0,
			"CompiledPoseProgram missing contiguous input indices");
		Require(compiled->CompiledBlendTrees.size() == compiled->BlendTreeList.size() && compiled->BlendTreeList.size() == 1,
			"CompiledBlendTrees mismatch");

		std::vector<glm::mat4> globals, skin;
		pose[0].Translation = {1.5f, -0.5f, 2.0f};
		pose[0].Rotation = glm::normalize(glm::angleAxis(0.7f, glm::vec3(0, 1, 0)));
		pose[0].Scale = {1.2f, 0.8f, 1.5f};
		rig.Matrices(pose, globals, skin);
		const glm::mat4 refMat = glm::translate(glm::mat4(1), pose[0].Translation)
			* glm::mat4_cast(pose[0].Rotation) * glm::scale(glm::mat4(1), pose[0].Scale);
		for (int c = 0; c < 4; ++c)
			for (int r = 0; r < 4; ++r)
				Require(std::abs(globals[0][c][r] - refMat[c][r]) < 1e-5f, "Fast TRS matrix composition diverged");
	}

	// Verify 4-tier distance Animation LOD and AlwaysUpdate bypass + parallel multi-actor evaluation.
	{
		auto lodScene = CreateRef<Scene>();
		Entity cam = lodScene->CreateEntity("Cam");
		cam.AddComponent<C_Camera>().Primary = true;
		lodScene->SetLocalTransform(cam, {0, 0, 0}, {0, 0, 0}, {1, 1, 1});

		SkeletonArtifact animRig = rig;
		AnimationClipArtifact3D clip;
		clip.Name = "Idle"; clip.Duration = 1.0f; clip.FrameRate = 30.0f;
		BoneTrack track; track.Bone = 1;
		track.Rotation = {{0.0f, glm::quat(1,0,0,0)}, {1.0f, glm::angleAxis(1.0f, glm::vec3(0,1,0))}};
		clip.Tracks.push_back(track);
		animRig.Clips.push_back(clip);
		auto model = Model::CreateSkeletonOnly(std::move(animRig));

		const float distances[5] = { 5.0f, 15.0f, 35.0f, 65.0f, 65.0f };
		std::vector<Entity> actors;
		for (int i = 0; i < 8; ++i)
		{
			Entity e = lodScene->CreateEntity("Actor" + std::to_string(i));
			const float z = distances[i < 5 ? i : 0];
			lodScene->SetLocalTransform(e, {0, 0, z}, {0, 0, 0}, {1, 1, 1});
			auto& sm = e.AddComponent<SkinnedMeshComponent>();
			sm.Model = model;
			sm.ResolvedHandle = sm.MeshHandle;
			sm.ResolvedPrimitive = sm.PrimitiveType;
			sm.ImportRevision = 0;
			auto& an = e.AddComponent<AnimatorComponent>();
			an.BindingKind = AnimatorTargetKind::Skeletal;
			an.DefaultMotion = { AnimatorMotionKind::SkeletalClipName, AssetHandle(0), "Idle" };
			an.EnableAnimationLOD = true;
			an.AlwaysUpdate = (i >= 4); // Actor 4 at 65m has AlwaysUpdate=true and must stay at 60Hz!
			actors.push_back(e);
		}
		Require(lodScene->OnRuntimeStart(), "LOD test scene failed to start");
		AnimationMontage action;
		action.Segments={{1,AssetHandle(9),0,60000}};
		action.Sections={{1,"Loop",0,1}};
		action.Notifies={{1,1,"Hit",1000,1000},{2,1,"Foot",18000,0}};
		auto program=CreateRef<MontageProgram>();
		Require(program->Compile(action,error),"LOD montage");
		auto binding=CreateRef<MontageBinding>();
		binding->Implicit=true;
		binding->Program=program;
		binding->Clips={0};
		binding->Mask={1};
		binding->ProjectGeneration=AssetManager::Get().GetProjectGeneration();
		binding->MeshRevision=AssetManager::Get().GetAssetImportRevision(AssetHandle(0));
		for (auto actor:actors)
		{
			auto& rt=actor.GetComponent<AnimatorComponent>().Runtime;
			rt.Montage=CreateRef<MontagePlayer>();
			rt.Montage->Listening=true;
			rt.Montage->Play(binding,"",0,1);
		}
		for (int step = 0; step < 60; ++step)
			lodScene->OnRuntimeStep(false);

		const auto& nearAnim = actors[0].GetComponent<AnimatorComponent>().Runtime;
		const auto& midAnim  = actors[1].GetComponent<AnimatorComponent>().Runtime;
		const auto& farAnim  = actors[2].GetComponent<AnimatorComponent>().Runtime;
		const auto& distAnim = actors[3].GetComponent<AnimatorComponent>().Runtime;
		const auto& alwaysAnim = actors[4].GetComponent<AnimatorComponent>().Runtime;
		Require(nearAnim.CurrentLODTier == AnimationLODTier::Full && nearAnim.PoseEvaluations >= 60, "LOD Full tier mismatch");
		Require(midAnim.CurrentLODTier == AnimationLODTier::Reduced30Hz && midAnim.PoseEvaluations < nearAnim.PoseEvaluations && midAnim.PoseEvaluations >= 25, "LOD 30Hz tier mismatch");
		Require(farAnim.CurrentLODTier == AnimationLODTier::Low15Hz && farAnim.PoseEvaluations < midAnim.PoseEvaluations && farAnim.PoseEvaluations >= 12, "LOD 15Hz tier mismatch");
		Require(distAnim.CurrentLODTier == AnimationLODTier::Distant10Hz && distAnim.PoseEvaluations < farAnim.PoseEvaluations && distAnim.PoseEvaluations >= 5, "LOD Distant tier mismatch");
		Require(alwaysAnim.CurrentLODTier == AnimationLODTier::Full && alwaysAnim.PoseEvaluations == nearAnim.PoseEvaluations, "AlwaysUpdate did not bypass Animation LOD");
		Require(Near(distAnim.Time, 1.0f, 0.02f), "Distant Animation LOD stopped advancing clip clock");
		for (auto actor:actors)
		{
			auto& m=*actor.GetComponent<AnimatorComponent>().Runtime.Montage;
			Require(m.Instance && m.Iteration==2 && m.Time==0 && m.Events.size()==3 && m.Windows.empty(),
				"Montage logic depended on pose LOD or ticked twice");
		}
		// Verify parallel actors at same distance produced identical bone matrices.
		const auto& bones0 = actors[0].GetComponent<SkinnedMeshComponent>().Bones;
		const auto& bones5 = actors[5].GetComponent<SkinnedMeshComponent>().Bones;
		Require(bones0.size() == bones5.size() && bones0.size() == 3, "Parallel actor bones size mismatch");
		for (size_t b = 0; b < bones0.size(); ++b)
			for (int c = 0; c < 4; ++c)
				for (int r = 0; r < 4; ++r)
					Require(std::abs(bones0[b][c][r] - bones5[b][c][r]) < 1e-5f, "Parallel animation evaluation diverged");
		lodScene->OnRuntimeStop();
	}
}

static void TestCinematics(const char* samplePath)
{
	using namespace TomCat;
	using K = TimelineAsset::Kind;
	std::string text, error;
	AnimatorControllerAsset controller;
	controller.Version=3;
	controller.TargetKind=AnimatorTargetKind::Skeletal;
	controller.InitialState="Locomotion";
	controller.InitialStateId=20;
	controller.Parameters.push_back({"Speed",AnimatorParameterType::Float,false,0,0,10});
	controller.States.push_back({"Locomotion",AssetHandle(0),1,20,AnimatorMotionKind::BlendTree,"",30});
	controller.BlendTrees.push_back({30,10,1,{{31,0,0,AssetHandle(0),"Idle"},
		{32,2,0,AssetHandle(0),"Walk"},{33,6,0,AssetHandle(0),"Run"}}});
	Require(AnimatorControllerAssetCodec::Encode(controller,text,error), "Tree encode");
	Require(AnimatorControllerAssetCodec::Decode(text,controller,error), "Tree decode");
	TestMontage(controller);
	TestPoseGraph(controller);
	const auto& tree=controller.BlendTrees.front();
	Require(tree.Evaluate(-1).Right==0 && tree.Evaluate(2).Left==1 && tree.Evaluate(7).Left==2,"Tree endpoints");
	auto graph=CreateRef<CompiledAnimatorGraph>();
	Require(CompiledAnimatorGraph::Compile(controller.BuildGraph(1),*graph,error),"Compile tree");
	AnimatorGraphInstance instance;
	AnimatorCore::BindGraph(instance,graph);
	AnimatorCore::Initialize(instance,true,true,{},AnimatorLoopOverride::Inherit,nullptr);
	AnimatorCore::Tick(instance,0.25,1,AnimatorLoopOverride::Inherit,nullptr);
	Require(AnimatorCore::SetFloat(instance,"Speed",4) && Near(float(instance.Clock.LoopTime),0.25f),"Parameter reset phase");
	auto bad=controller;
	bad.BlendTrees[0].Children[1].Threshold=0;
	Require(!AnimatorControllerAssetCodec::Validate(bad,error),"Duplicate threshold accepted");

	auto nested=controller;
	nested.Parameters.push_back({"Direction",AnimatorParameterType::Float,false,0,0,11});
	auto sub=tree;
	sub.Id=40; sub.ParameterYId=11;
	sub.Children[2].Threshold=0; sub.Children[2].Y=2;
	nested.BlendTrees.push_back(sub);
	auto& branch=nested.BlendTrees[0].Children[1];
	branch.TreeId=40; branch.ClipName.clear();
	Require(AnimatorControllerAssetCodec::Encode(nested,text,error) &&
		AnimatorControllerAssetCodec::Decode(text,nested,error),"2D nested round trip");
	Require(nested.BlendTrees[0].Children[1].TreeId==40 && nested.BlendTrees[1].ParameterYId==11,"Lost nested tree");
	auto weights=sub.EvaluateWeights(0,2);
	Require(weights[2]==1 && weights[0]==0,"Cartesian endpoint");
	for (float x=-3;x<5;x+=.125f)
	{
		auto w=sub.EvaluateWeights(x,.25f);
		Require(*std::min_element(w.begin(),w.end())>=0 && Near(std::accumulate(w.begin(),w.end(),0.f),1),"2D weights");
	}
	auto cyclic=nested;
	auto& back=cyclic.BlendTrees[1].Children[0]; back.TreeId=30; back.ClipName.clear();
	Require(!AnimatorControllerAssetCodec::Validate(cyclic,error),"Cycle accepted");
	nested.BlendTrees[1].Children[2].Y=0;
	Require(!AnimatorControllerAssetCodec::Validate(nested,error),"Duplicate 2D point accepted");

	auto sequence=CreateRef<TimelineAsset>();
	sequence->Slots={{1,"Brain",K::Brain},{2,"Wide",K::Camera},{3,"Close",K::Camera},{4,"Actor",K::Animator}};
	sequence->Tracks={{1,"Shots",K::Brain,1,false,{{1,0,150000,2},{2,90000,180000,3},{3,240000,120000,2}}},
		{2,"Motion",K::Animator,4,false,{{4,0,360000,0,AssetHandle(41),30,10,0,12000,12000,1,true,
			{{0,0},{60000,2},{180000,6},{300000,2},{360000,0}}}}},
		{3,"Signal",K::Signal,0,false,{},{{2,180000,"Peak"},{1,0,"Start"}}}};
	if (samplePath)
	{
		auto dir=std::filesystem::path(samplePath);
		auto demo=CreateRef<Scene>();
		demo->SetSceneName("Six Second Sprint");
		auto make=[&](uint64_t id,const char* name,glm::vec3 pos) {
			Entity e=demo->CreateEntityWithUUID(UUID(id),name);
			e.GetComponent<Transform>()._Translation=pos;
			return e;
		};
		auto main=make(901,"Main Camera",{0,1,-3.6f});
		auto& cam=main.AddComponent<C_Camera>();
		cam._Camera.SetPerspective(glm::radians(60.f),0.1f,150);
		cam.BackgroundColor={.055f,.09f,.14f,1};
		main.AddComponent<CameraBrain>();
		main.AddComponent<AudioListener>();
		for (int i=0;i<2;++i)
		{
			auto& v=make(902+i,i ? "Close" : "Wide",{0,1,-3.6f}).AddComponent<VirtualCamera>();
			v.AllowGameplay=i==0;
			v.FollowEnabled=v.OverrideLens=true;
			v.Follow=904;
			v.Offset={0,1,-3.6f};
			v.FovDegrees=i ? 36.f : 60.f;
		}
		auto actor=make(904,"Sprinter",{0,0,0});
		actor.GetComponent<Transform>()._Rotation.y=glm::radians(-32.f);
		auto& mesh=actor.AddComponent<SkinnedMeshComponent>();
		mesh.MeshHandle=AssetHandle(820000000000000002ULL);
		mesh.Skeleton=AssetHandle(820000000000000003ULL);
		auto& anim=actor.AddComponent<AnimatorComponent>();
		anim.ControllerHandle=AssetHandle(820000000000000007ULL);
		anim.BindingKind=AnimatorTargetKind::Skeletal;
		anim.AlwaysUpdate=true;
		auto owner=make(905,"Six Second Sprint",{0,0,0});
		auto& d=owner.AddComponent<TimelineDirector>();
		d.Timeline=AssetHandle(820000000000000008ULL);
		d.PlayOnStart=true;
		d.Bindings={{1,901},{2,902},{3,903},{4,904}};
		CSharpScriptEntry script;
		script.AttachmentID=UUID(916);
		script.ScriptAsset=AssetHandle(820000000000000009ULL);
		script.LastKnownClassName="SprintSignals";
		owner.AddComponent<CSharpScripts>().Scripts.push_back(script);
		auto sun=make(906,"Sun",{0,4,-2});
		sun.AddComponent<Light3D>().Intensity=3;
		sun.GetComponent<Transform>()._Rotation=glm::radians(glm::vec3(42,-25,0));
		auto box=[&](uint64_t id,const char* name,glm::vec3 pos,glm::vec3 size,glm::vec4 color) {
			auto e=make(id,name,pos);
			auto& m=e.AddComponent<MeshComponent>(); m.PrimitiveType=1; m.Color=color;
			e.GetComponent<Transform>()._Scale=size;
		};
		box(907,"Stage",{0,-.09f,0},{14,.15f,12},{.12f,.18f,.25f,1});
		for (int i=0;i<2;++i)
			box(908+i,"Lane marking",{i ? .95f : -.95f,-.014f,0},{.05f,.01f,10},{.95f,.57f,.14f,1});
		for (auto id : demo->GetEntityOrder())
		{
			auto e=demo->FindEntityByUUID(id);
			const auto& tr=e.ReadComponent<Transform>();
			Require(demo->SetLocalTransform(e,tr._Translation,tr._Rotation,tr._Scale),"Demo transform");
		}
		Require(SceneArchiveCodec::Encode(demo,text,error),"Demo scene");
		std::ofstream(dir/"Sprint.tomcat")<<text;
		auto take=*sequence;
		take.Tracks[1].Clips[0].Source=anim.ControllerHandle;
		take.Tracks[2].Markers.erase(take.Tracks[2].Markers.begin()+1);
		Require(take.Encode(text,error),"Demo timeline");
		std::ofstream(dir/"Sprint.tctimeline")<<text;
		Require(AnimatorControllerAssetCodec::Encode(controller,text,error),"Demo controller");
		std::ofstream(dir/"Locomotion.tccontroller")<<text;
	}
	Require(sequence->Encode(text,error) && TimelineAsset::Decode(text,*sequence,error),"Timeline roundtrip");
	auto malformed=text;
	malformed.replace(malformed.find("Rate: 1"),7,"Rate: bogus");
	TimelineAsset rejected;
	Require(!TimelineAsset::Decode(malformed,rejected,error),"Malformed rate accepted");
	auto invalid=*sequence;
	invalid.Tracks[0].Clips[2].Start=100000;
	Require(!invalid.Validate(error),"Triple overlap accepted");
	auto w=tree.Evaluate(sequence->Tracks[1].Clips[0].Value(120000,0));
	Require(w.Left==1 && w.Right==2 && Near(w.Mix,0.5f),"2 s walk / run");
	TimelineDirector::State clock;
	clock.Asset=sequence;
	clock.Play();
	clock.Advance(0);
	clock.Advance(3);
	clock.Paused=true;
	clock.Advance(1);
	Require(clock.Tick==180000 && clock.Events.size()==2 && clock.Events[1].Key=="Peak","Signal boundary");
	clock.Seek(2);
	Require(clock.Events.size()==2,"Seek emitted signals");
	clock.Paused=false;
	clock.Advance(4);
	Require(!clock.Playing && clock.Events.size()==4 && clock.Events.back().Finished,"Once completion");
	for (int rate : {30,60,144})
	{
		clock.Play();
		for (int step=0;step<rate*3;++step) clock.Advance(1./rate);
		Require(clock.Tick==180000 && clock.Events.size()==2,"Frame rate changed signal boundary");
	}
	clock.Play();
	clock.Loop=true;
	clock.Advance(12);
	Require(clock.Tick==0 && clock.Events.size()==5,"Loop zero markers");
	clock.Skip();
	Require(clock.Events.back().Skipped,"Skip");
	clock.Play();
	clock.Advance(60000);
	Require(clock.Paused && !clock.Diagnostic.empty() && clock.Events.empty(),"Signal budget");
	auto motion=sequence->Tracks[1];
	Require(Near(motion.At(6000).Weight,.5f) && Near(motion.At(354000).Weight,.5f),"Animation fades");
	motion.Muted=true;
	Require(!motion.At(6000).A,"Muted animation claimed pose");
	// The original six-second fixture predates orbit, shake and root motion.
	if (std::ifstream input{"Samples/Cinematics/Assets/Sprint.tomcat",std::ios::binary};input)
	{
		std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input),{}};
		auto original=CreateRef<Scene>();
		Require(SceneArchiveCodec::Decode(bytes,original,"Sprint.tomcat",false),"Legacy virtual camera fields required");
		Require(!original->FindEntityByUUID(UUID(902)).ReadComponent<VirtualCamera>().Orbit,"Legacy orbit default");
	}
	auto scene=CreateRef<Scene>();
	auto main=scene->CreateEntity("Main");
	auto& cam=main.AddComponent<C_Camera>();
	cam.Primary=true;
	cam._Camera.SetPerspective(glm::radians(60.f),0.1f,100.f);
	auto& brain=main.AddComponent<CameraBrain>();
	auto wide=scene->CreateEntityWithUUID(UUID(101),"Wide");
	wide.AddComponent<VirtualCamera>();
	auto close=scene->CreateEntityWithUUID(UUID(102),"Close");
	auto& v=close.AddComponent<VirtualCamera>();
	v.OverrideLens=true;
	v.FovDegrees=36;
	scene->OnViewportResize(800,600);
	scene->UpdateCameraBrains(0);
	Require(brain.Runtime.Current==101,"Stable camera tie");
	v.AllowGameplay=false;
	auto director=scene->CreateEntity("Director");
	auto& d=director.AddComponent<TimelineDirector>();
	{
		auto extra=CreateRef<TimelineAsset>();
		extra->Slots={{10,"Local",K::Transform}};
		extra->Tracks={{1,"TRS",K::Transform,10,false,{{11,0,120000}}},
			{2,"Music",K::Audio,0,false,{{12,0,120000,0,AssetHandle(19)}}},
			{3,"Marker",K::Signal,0,false,{},{{1,30000,"Test"}}}};
		auto& track=extra->Tracks[0];
		track.Locked=track.Solo=true;
		track.Clips.front().Poses={{0},{120000,{4,0,0},{0,90,0},{2,2,2}}};
		Require(extra->Encode(text,error) && TimelineAsset::Decode(text,*extra,error),"Transform/audio round trip");
		Require(extra->Tracks[0].Locked && extra->HasSolo(),"Solo/lock lost");
		auto target=scene->CreateEntity("Moving");
		d.Bindings={{10,target.GetUUID()}};
		d.Runtime.Asset=extra;
		d.Runtime.Play(); d.Runtime.Advance(1);
		Require(d.Runtime.Events.empty(),"Non-solo signal fired");
		scene->SampleCinematicPreview();
		const auto& tr=target.ReadComponent<Transform>();
		Require(Near(tr._Translation.x,2) && Near(tr._Scale.x,1.5f) && Near(tr._Rotation.y,glm::radians(45.f)),"Local pose");
		d.Runtime.Seek(.25); scene->SampleCinematicPreview();
		Require(Near(tr._Translation.x,.5f),"Reverse Transform seek");
		d.Runtime.Stop(); scene->SampleCinematicPreview();
		Require(Near(tr._Translation.x,0) && Near(tr._Scale.x,1),"Transform release");
		auto& orbit=wide.GetComponent<VirtualCamera>();
		orbit.Orbit=orbit.FollowEnabled=true; orbit.Follow=target.GetUUID();
		orbit.Elevation=0; orbit.Radius=4; orbit.OrbitSpeed=90;
		scene->UpdateCameraBrains(1,true);
		Require(Near(brain.Runtime.Output.Position.x,4,.001f),"Orbit angle");
		orbit.ShakeAmplitude=.5f; orbit.ShakeFrequency=1;
		scene->UpdateCameraBrains(.125,true);
		auto shaken=brain.Runtime.Output.Position;
		orbit.ShakeAmplitude=0;
		scene->UpdateCameraBrains(0,true);
		Require(glm::length(shaken-brain.Runtime.Output.Position)>.02f,"Camera shake");
		orbit=VirtualCamera{};
		extra->Tracks[0].Clips[0].Poses[0].Scale.x=0;
		Require(!extra->Validate(error),"Zero Transform scale accepted");
	}

	d.Timeline=AssetHandle(21);
	d.Bindings={{1,main.GetUUID()},{2,101},{3,102}};
	d.Runtime.Asset=sequence;
	d.Runtime.Play();
	for (double t : {2.,5.,2.})
	{
		d.Runtime.Seek(t);
		scene->SampleCinematicPreview();
		Require(Near(glm::degrees(brain.Runtime.Output.Lens),t==2 ? 48.f : 60.f,0.01f),"Absolute shot blend");
	}
	glm::mat4 vp;
	Require(scene->GetRuntimeCameraViewProjection(main,vp) && Near(std::abs(vp[1][1]),1/std::tan(glm::radians(24.f))),"Projection mismatch");
	d.Bindings[3]=999;
	scene->SampleCinematicPreview();
	Require(brain.Runtime.Current==101 && Near(glm::degrees(brain.Runtime.Output.Lens),60.f),"Missing shot fallback");
	d.Bindings[3]=102;
	d.Runtime.Advance(4);
	scene->EvaluateDirectors(0,true);
	scene->UpdateCameraBrains(0);
	Require(!brain.Runtime.Directed,"Director did not release camera");
	Require(SceneArchiveCodec::Encode(scene,text,error),"Cinematics scene encode");
	auto copy=CreateRef<Scene>();
	std::vector<uint8_t> bytes(text.begin(),text.end());
	Require(SceneArchiveCodec::Decode(bytes,copy,"Cinematics.tomcat",false),"Cinematics scene decode");
	auto& result=copy->FindEntityByUUID(director.GetUUID()).GetComponent<TimelineDirector>();
	auto& competitor=scene->CreateEntity("Rival").AddComponent<TimelineDirector>();
	competitor.Priority=20;
	competitor.Bindings=d.Bindings;
	competitor.Runtime.Asset=sequence;
	competitor.Runtime.Play();
	competitor.Runtime.Seek(3);
	auto& original=director.GetComponent<TimelineDirector>();
	original.Runtime.Play();
	scene->SampleCinematicPreview();
	Require(brain.Runtime.Current==102 && !original.Runtime.Diagnostic.empty(),"Director priority collision");
	competitor.Enabled=false;
	original.Runtime.Stop();
	scene->SampleCinematicPreview();
	Require(brain.Runtime.Current==101 && !brain.Runtime.Directed,"Gameplay handoff");
	auto& wideConfig=wide.GetComponent<VirtualCamera>();
	wideConfig.FollowEnabled=true;
	wideConfig.Follow=director.GetUUID();
	wideConfig.Damping=1;
	scene->UpdateCameraBrains(0,true);
	scene->SetWorldTransform(director,glm::vec3(10,0,0),glm::vec3(0),glm::vec3(1));
	scene->UpdateCameraBrains(1);
	Require(Near(brain.Runtime.Output.Position.x,10*(1-std::exp(-1.f))),"Damping");
	auto pose=brain.Runtime.Output.Transform();
	Require(scene->GetRuntimeCameraViewProjection(main,vp) && brain.Runtime.Output.Transform()==pose,"Camera query advanced damping");
	v.AllowGameplay=true; v.Priority=20;
	scene->UpdateCameraBrains(0.1);
	pose=brain.Runtime.Output.Transform();
	v.Priority=-10;
	scene->UpdateCameraBrains(0);
	Require(nearbyint(brain.Runtime.Output.Position.x*1000)==nearbyint(pose[3].x*1000),"Blend interruption jumped");
	Require(result.Bindings==original.Bindings && !result.Runtime.Asset && uint64_t(result.Timeline)==21,"Director persistence");
	auto remapped=Scene::Copy(scene);
	Require(remapped && !remapped->FindEntityByUUID(director.GetUUID()).ReadComponent<TimelineDirector>().Runtime.Asset,"Copied playback state");
	std::unordered_map<UUID,UUID> refs={{UUID(101),UUID(5001)},{director.GetUUID(),UUID(5002)}};
	auto clone=remapped->FindEntityByUUID(director.GetUUID());
	auto cloneCamera=remapped->FindEntityByUUID(UUID(101));
	auto& registry=ComponentRegistry::Get();
	Require(registry.RemapEntityReferences(clone,refs,MissingEntityReferencePolicy::Clear,error) &&
		registry.RemapEntityReferences(cloneCamera,refs,MissingEntityReferencePolicy::Clear,error) &&
		clone.ReadComponent<TimelineDirector>().Bindings.at(2)==5001 &&
		cloneCamera.ReadComponent<VirtualCamera>().Follow==5002,"Director / Follow remapping");
	cam._Camera.SetOrthographic(5,0,100);
	wideConfig.Damping=0;
	wideConfig.DeadZone={.3f,.3f};
	scene->UpdateCameraBrains(0,true);
	scene->SetWorldTransform(director,glm::vec3(11,0,0),glm::vec3(0),glm::vec3(1));
	scene->UpdateCameraBrains(1);
	Require(Near(brain.Runtime.Output.Position.x,10),"Orthographic dead zone");
	main.AddComponent<PixelPerfectCamera2D>();
	wideConfig.OverrideLens=true;
	wideConfig.OrthoSize=17;
	scene->UpdateCameraBrains(0,true);
	Require(Near(brain.Runtime.Output.Lens,5),"Pixel Perfect lens takeover");
}

static void WriteNightStation(const std::filesystem::path& destination)
{
	using namespace TomCat;
	std::ifstream file("Samples/Cinematics/Assets/Sprint.tomcat",std::ios::binary);
	std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file),{}};
	auto scene=CreateRef<Scene>();
	Require(SceneArchiveCodec::Decode(bytes,scene,"Sprint.tomcat",false),"Read Sprint fixture");
	scene->SetSceneName("Night Station");
	auto get=[&](uint64_t id){ return scene->FindEntityByUUID(UUID(id)); };
	auto actor=get(904);
	auto& animator=actor.GetComponent<AnimatorComponent>();
	animator.RootMotion=true; animator.RootBone=0; animator.RootMotionTarget=1;
	auto& player=actor.AddComponent<CharacterController3D>();
	player.Offset={0,.92f,0}; player.Radius=.32f;
	scene->SetLocalTransform(actor,{-1,.03f,-3},{0,glm::radians(180.f),0},{1,1,1});
	get(905).GetComponent<TimelineDirector>().PlayOnStart=false;
	get(902).GetComponent<VirtualCamera>().Offset={-.95f,1.55f,-3.25f};
	get(903).GetComponent<VirtualCamera>().Offset={.72f,1.28f,-2.85f};
	auto& env=get(906).AddComponent<Environment3D>();
	env.SkyColor={.008f,.016f,.05f,1}; env.GroundColor={.02f,.03f,.045f,1};
	env.AmbientIntensity=.3f; env.BloomStrength=.17f;
	get(906).GetComponent<Light3D>().Intensity=.45f;
	auto floor=get(907);
	floor.AddComponent<BoxCollider3D>();
	auto& mat=floor.GetComponent<MeshComponent>();
	mat.Metallic=.72f; mat.Roughness=.13f;
	scene->SetLocalTransform(floor,{0,-.1f,1},{0,0,0},{16,.2f,22});
	auto make=[&](uint64_t id,std::string name,glm::vec3 pos,glm::vec3 scale){
		auto obj=scene->CreateEntityWithUUID(UUID(id),name);
		Require(scene->SetLocalTransform(obj,pos,{0,0,0},scale),"Station transform");
		return obj;
	};
	auto box=[&](uint64_t id,std::string name,glm::vec3 pos,glm::vec3 size,glm::vec3 color,bool solid=false,float glow=0.f){
		auto obj=make(id,name,pos,size);
		auto& m=obj.AddComponent<MeshComponent>();
		m.PrimitiveType=1; m.Color=glm::vec4(color,1); m.Roughness=.22f; m.Metallic=.5f;
		m.Emission=m.Color; m.EmissionIntensity=glow;
		if (solid) obj.AddComponent<BoxCollider3D>();
		return obj;
	};
	for (int i=0;i<3;++i)
		box(1000+i,"Step "+std::to_string(i),{0,.075f*(i+1),-.5f+i*.6f},{4,.15f*(i+1),.6f},{.15f,.22f,.28f},true);
	box(1003,"Platform",{0,.225f,3},{4,.45f,4},{.09f,.16f,.24f},true);
	box(1004,"Barrier",{0,1.f,4.2f},{4,2,.2f},{.1f,.19f,.28f},true);
	box(1005,"Station sign",{-.6f,2.35f,4.1f},{1.8f,.35f,.08f},{.08f,.7f,1},false,2);
	box(1006,"Button",{-.1f,1.76f,4.015f},{.16f,.12f,.08f},{1,.29f,.03f},false,3);
	auto train=box(1007,"Train",{-4,1.45f,0},{2.6f,2.9f,11},{.16f,.26f,.33f});
	for (int i=0;i<7;++i)
	{
		auto window=box(1010+i,"Window",{-2.69f,1.87f,(i-3)*1.45f},{.04f,.84f,1.1f},{1,.65f,.25f},false,1.8f);
		Require(scene->SetParent(window,train),"Train window");
	}
	auto stripe=box(1018,"Livery",{-2.675f,1,0},{.03f,.14f,10.95f},{1,.23f,.06f},false,.5f);
	Require(scene->SetParent(stripe,train),"Train stripe");
	box(1020,"Roof",{0,4.32f,1},{9,.12f,22},{.04f,.08f,.15f});
	box(1021,"Sign frame",{-.6f,2.35f,4.17f},{1.96f,.5f,.12f},{.04f,.09f,.15f});
	box(1022,"Button surround",{-.1f,1.76f,4.08f},{.32f,.32f,.08f},{.06f,.07f,.1f});
	for (int i=0;i<5;++i)
		box(1023+i,"Route marker",{-1.25f+.23f*i,2.36f,4.048f},{.11f,.19f,.03f},{.03f,.075f,.1f});
	for (int i=0;i<2;++i)
		box(1030+i,"Rail",{-4.75f+1.5f*i,.055f,1},{.12f,.11f,22},{.32f,.43f,.55f});
	for (int i=0;i<14;++i)
	{
		float z=float(i)*1.5f-8;
		box(1100+i,"Pillar",{3.8f,2.2f,z},{.18f,4.4f,.18f},{.12f,.18f,.25f});
		box(1200+i,"Canopy strip",{.4f,4.2f,z},{7,.06f,.1f},{.45f,.77f,1},false,3);
		box(1300+i,"Track edge",{-2.25f,.03f,z},{.12f,.05f,1.25f},{1,.45f,.05f},false,1);
	}
	auto rig=make(1400,"Moving lights",{0,0,0},{1,1,1});
	auto& timetable=make(1401,"Arrivals",{0,0,0},{1,1,1}).AddComponent<TimelineDirector>();
	timetable.PlayOnStart=timetable.Loop=true;
	timetable.Timeline=AssetHandle(820000000000000010ULL);
	timetable.Bindings={{1,1007},{2,1400}};
	for (int i=0;i<256;++i)
	{
		auto lamp=make(2000+i,"Lamp "+std::to_string(i),{(i%8-3.5f)*1.35f,1.9f+.55f*(i%3),i/8*.63f-8},{1,1,1});
		Require(scene->SetParent(lamp,rig),"Moving light");
		auto& l=lamp.AddComponent<Light3D>();
		l.Type=1; l.Range=3.3f; l.Intensity=.95f; l.CastShadows=false;
		l.Color=i%5 ? glm::vec4(.14f,.48f,1,1) : glm::vec4(1,.38f,.05f,1);
	}
	std::string document,error;
	Require(SceneArchiveCodec::Encode(scene,document,error),"Write station fixture");
	std::ofstream(destination) << document;
}

static void TestVoxelBrush()
{
    using Grid=TomCat::VoxelTerrainData;
    using Brush=Grid::Tool;
    Grid grid;
    auto initial=grid.Encode();
    if (!grid.Stamp(Brush::Dig,{0,-4,0},3,1,0,0))
        throw std::runtime_error("voxel subtraction");
    auto solid=[&](int y){ return grid.points[Grid::At(20,Grid::Floor+y,20)].density>0; };
    if (!solid(0) || solid(-4) || !solid(-8))
        throw std::runtime_error("cave lost roof or floor");
    auto surface=grid.Build();
    bool roof=false,floor=false,top=false;
    for(auto& v:surface.vertices) {
        if(std::abs(glm::length(v.Normal)-1)>.001f) throw std::runtime_error("voxel normals");
        if(std::abs(v.Position.x)>1 || std::abs(v.Position.z)>1) continue;
        if(v.Position.y>0 && v.Normal.y>.8f) top=true;
        if(v.Position.y<0 && v.Position.y>-4 && v.Normal.y<-.8f) roof=true;
        if(v.Position.y<-4 && v.Normal.y>.8f) floor=true;
    }
    if(!roof || !floor || !top) throw std::runtime_error("cave winding");
    if(!grid.Stamp(Brush::Add,{0,.5f,0},4,1,2,0) || !solid(2) ||
       !grid.Stamp(Brush::Paint,{0,4,0},3,1,3,0) ||
       !grid.Stamp(Brush::Smooth,{0,4,0},3,1,0,0) ||
       !grid.Stamp(Brush::Flatten,{0,3,0},4,1,0,1))
        throw std::runtime_error("voxel tools");
    auto saved=grid.Encode(), corrupt=saved;
    corrupt[4]=char(255);
    if(!grid.Decode(initial) || !grid.Decode(saved) || grid.Decode(corrupt) ||
       grid.Decode(saved.substr(1)) || grid.Encode()!=saved)
        throw std::runtime_error("voxel serialization");
    std::string error, obj=grid.Build().Obj();
    std::vector<uint8_t> artifact;
    if(!TomCat::BuildMeshArtifact({reinterpret_cast<const uint8_t*>(obj.data()),obj.size()},
        "Terrain.obj",artifact,error) || artifact.empty() || Grid::Palette().empty())
        throw std::runtime_error("voxel import: "+error);
}

int main(int argc,char** argv)
{
	try
	{
		TomCat::Log::Init();
        if (argc==2 && std::string_view(argv[1])=="--benchmark-montage") { BenchmarkMontage(); return 0; }
        TestVoxelBrush();
		TomCat::TerrainData terrain;
        using Tool=TomCat::TerrainData::Tool;
        terrain.Stamp(Tool::Flatten,64,64,24,1,12);
        terrain.Stamp(Tool::Smooth,64,64,20,.5f);
        terrain.Stamp(Tool::Paint,64,64,16,.75f,0,1);
        auto saved=terrain.Encode();
        if (!terrain.Decode(saved) || terrain.Encode()!=saved || terrain.At(64,64).Weight[1]!=191 ||
            terrain.Decode(saved.substr(1)) || terrain.Encode()!=saved) throw std::runtime_error("terrain round trip");
        std::string obj,png;
        for(int x=0;x<2;++x) for(int z=0;z<2;++z) {
            terrain.Tile(x,z,obj,png);
            if(obj.empty() || png.size()<128) throw std::runtime_error("terrain tile missing");
        }
        if (argc==3 && std::string_view(argv[1])=="--write-terrain") {
            std::string error;
            if(!terrain.Save(argv[2],error)) throw std::runtime_error(error);
            return 0;
        }
        if (argc==3 && std::string_view(argv[1])=="--write-station") { WriteNightStation(argv[2]); return 0; }
		if (argc==2 && std::string_view(argv[1])=="--benchmark-cinematics") BenchmarkCinematics();
		TestCinematics(argc==3 && std::string_view(argv[1])=="--write-cinematics" ? argv[2] : nullptr);
		TestMultiSelectionPropertyTransaction();
		TestTilemapEditingAndTransform();
		TestTilemapCollisionMerge();
		TestTilemapCollisionAndPostProcessPersistence();
		TestSpriteRendererFlipPersistence();
		TestMirrorPayloadRepair();
		TestDeterministicParticleRuntime();
		TestLightAttenuation();
		TestRegistrySceneRoundTripAndReferences();
		TestPixelPerfectFrameAndPersistence();
		TestP0AnimatorAndParticleBaselines();
		TestP1AnimatorCoreContracts();
		TestP3ParticleCoreContracts();
		std::cout << "Advanced2DRegression: PASS\n";
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << "Advanced2DRegression: FAIL: " << error.what() << '\n';
		return 1;
	}
}
