#include "Tiles/TerrainExchangeDialogs.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/UI/Widgets.h"
#include "Shalltear/Editor/AssetBrowserOps.h"
#include "Shalltear/Editor/EditorDialogs.h"
#include "Shalltear/Editor/EditorTheme.h"

#include "Shalltear/Terrain/Terrain.h"
#include "Shalltear/Terrain/TerrainAsset.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Tiles/TerrainTileOps.h"
#include "Tiles/TileOps.h"
#include "Tools/TerrainEditing.h"
#include "Tools/TerrainLayerOps.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>

namespace Shalltear::TerrainEditor {

	namespace {

		namespace fs = std::filesystem;

		using EditorTheme::ColorToken;
		using EditorTheme::MetricToken;
		using TerrainImpl::TileCoord;

		constexpr UI::PopupFlags DIALOG_FLAGS = UI::PopupFlags::NoOutsideDismiss | UI::PopupFlags::Center | UI::PopupFlags::Scrim;
		constexpr f32 LABEL_PX = 112.0f;
		constexpr f32 CARD_PX = 520.0f;
		constexpr std::string_view Formats[] = {"RAW", "PNG"};
		constexpr std::string_view Bits[] = {"16", "8"};
		constexpr std::string_view Orders[] = {"Little (Windows)", "Big (Mac)"};
		constexpr std::string_view Targets[] = {"Selected Tiles", "Whole Terrain", "New Tiles", "Tiles From a Folder"};
		constexpr std::string_view LayerCounts[] = {"1 (gray)", "4 (RGBA)"};
		constexpr std::string_view Resolutions[] = {"256 cells", "512 cells", "1024 cells"};
		constexpr u32 RESOLUTION_PAGES[] = {1, 2, 4};
		constexpr std::string_view Ranges[] = {"128 m", "256 m", "512 m", "1,024 m", "2,048 m", "4,096 m", "8,192 m", "16,384 m"};
		constexpr f32 RANGE_METERS[] = {128.0f, 256.0f, 512.0f, 1024.0f, 2048.0f, 4096.0f, 8192.0f, 16384.0f};
		constexpr f64 STEPS = 65536.0;

		Terrain* TerrainById(u64 id) {
			Object* object = id != 0 ? ObjectRegistry::Resolve(id) : nullptr;
			return object && TypeRegistry::IsDerivedFrom(object->GetType(), Terrain::GetReflectType()) ? static_cast<Terrain*>(object) : nullptr;
		}

		f32 TextPx() {
			return EditorTheme::GetMetric(MetricToken::FontBody);
		}

		UI::ElementHandle OpenCard(UI::Context& context, std::string_view title) {
			UI::ElementHandle card = context.CreateElement();
			UI::Style style;
			style.width = UI::Length::Pixel(CARD_PX);
			context.SetStyle(card, style);
			context.AddClass(card, EditorTheme::Class::PopupCard);
			UI::Context* contextPtr = &context;
			context.Events(card).onPopupClosed = [contextPtr, card]() { contextPtr->DestroyElementNextUpdate(card); };
			UI::ElementHandle heading = context.CreateElement();
			context.AppendChild(card, heading);
			UI::Style headingStyle;
			headingStyle.margin = {0.0f, 0.0f, 0.0f, 10.0f};
			context.SetStyle(heading, headingStyle);
			context.SetText(heading, UISystem::GetDefaultFont(), EditorTheme::GetMetric(MetricToken::FontHeading), EditorTheme::GetColor(ColorToken::Text), title);
			return card;
		}

		UI::ElementHandle FormRow(UI::Context& context, UI::ElementHandle card, std::string_view label, std::string_view tooltip) {
			UI::ElementHandle row = context.CreateElement();
			context.AppendChild(card, row);
			UI::Style rowStyle;
			rowStyle.flexDirection = UI::FlexDirection::Row;
			rowStyle.alignItems = UI::Align::Center;
			rowStyle.margin = {0.0f, 2.0f, 0.0f, 2.0f};
			context.SetStyle(row, rowStyle);
			UI::ElementHandle name = context.CreateElement();
			context.AppendChild(row, name);
			UI::Style nameStyle;
			nameStyle.width = UI::Length::Pixel(LABEL_PX);
			nameStyle.flexShrink = 0.0f;
			context.SetStyle(name, nameStyle);
			context.SetText(name, UISystem::GetDefaultFont(), TextPx(), EditorTheme::GetColor(ColorToken::TextDim), label);
			context.SetTooltip(name, tooltip);
			return row;
		}

		void Grow(UI::Context& context, UI::ElementHandle element) {
			UI::Style style = context.GetStyle(element);
			style.flexGrow = 1.0f;
			context.SetStyle(element, style);
		}

		UI::ElementHandle Line(UI::Context& context, UI::ElementHandle card, ColorToken color) {
			UI::ElementHandle line = context.CreateElement();
			context.AppendChild(card, line);
			UI::Style style;
			style.margin = {0.0f, 6.0f, 0.0f, 0.0f};
			context.SetStyle(line, style);
			context.SetHoverable(line, false);
			context.SetText(line, UISystem::GetDefaultFont(), TextPx(), EditorTheme::GetColor(color), "");
			return line;
		}

		UI::ElementHandle TextRow(UI::Context& context, UI::ElementHandle card, std::string_view label, std::string_view tooltip, std::string_view text) {
			UI::ElementHandle row = FormRow(context, card, label, tooltip);
			UI::Widgets::TextFieldDesc desc;
			desc.text = text;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = TextPx();
			UI::ElementHandle field = UI::Widgets::TextField(context, row, desc);
			Grow(context, field);
			return field;
		}

		UI::Widgets::NumberFieldParts NumberRow(UI::Context& context, UI::ElementHandle card, std::string_view label, std::string_view tooltip, f64 value,
												i32 decimals, std::function<void(f64)> onChange = {}) {
			UI::ElementHandle row = FormRow(context, card, label, tooltip);
			UI::Widgets::NumberFieldDesc desc;
			desc.value = value;
			desc.decimals = decimals;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = TextPx();
			desc.onChange = std::move(onChange);
			UI::Widgets::NumberFieldParts parts = UI::Widgets::NumberField(context, row, desc);
			Grow(context, parts.root);
			return parts;
		}

		UI::Widgets::DropdownParts ChoiceRow(UI::Context& context, UI::ElementHandle card, std::string_view label, std::string_view tooltip,
											 std::span<const std::string_view> items, u32 selected, std::function<void(u32)> onSelect) {
			UI::ElementHandle row = FormRow(context, card, label, tooltip);
			UI::Widgets::DropdownDesc desc;
			desc.items = items;
			desc.selected = selected;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = TextPx();
			desc.onSelect = std::move(onSelect);
			UI::Widgets::DropdownParts parts = UI::Widgets::Dropdown(context, row, desc);
			Grow(context, parts.root);
			return parts;
		}

		void CheckRow(UI::Context& context, UI::ElementHandle card, std::string_view label, std::string_view tooltip, bool value, std::function<void(bool)> onChange) {
			UI::ElementHandle row = FormRow(context, card, label, tooltip);
			UI::Widgets::Checkbox(context, row, value, std::move(onChange));
		}

		void AddButton(UI::Context& context, UI::ElementHandle row, std::string_view label, std::function<void()> onClick) {
			UI::Widgets::ButtonDesc desc;
			desc.label = label;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = EditorTheme::GetMetric(MetricToken::FontRow);
			desc.onClick = std::move(onClick);
			UI::ElementHandle button = UI::Widgets::Button(context, row, desc);
			UI::Style style = context.GetStyle(button);
			style.margin = {6.0f, 0.0f, 0.0f, 0.0f};
			context.SetStyle(button, style);
		}

		UI::ElementHandle ButtonRow(UI::Context& context, UI::ElementHandle card) {
			UI::ElementHandle buttons = context.CreateElement();
			context.AppendChild(card, buttons);
			UI::Style style;
			style.flexDirection = UI::FlexDirection::Row;
			style.justifyContent = UI::Align::End;
			style.margin = {0.0f, 10.0f, 0.0f, 0.0f};
			context.SetStyle(buttons, style);
			return buttons;
		}

		void BrowseButton(UI::Context& context, UI::ElementHandle field, std::function<void()> onPicked) {
			const UI::Element* pod = context.GetElement(field);
			if (!pod) {
				return;
			}
			UI::Context* contextPtr = &context;
			AddButton(context, context.MakeHandle(pod->parent), "Browse...", [contextPtr, field, onPicked = std::move(onPicked)]() {
				EditorDialogs::FileDialogDesc desc;
				desc.title = "Choose a file";
				desc.physicalFolder = AssetBrowserOps::GetProjectRootPhysical().ToString();
				EditorDialogs::PickFiles(*contextPtr, desc, [contextPtr, field, onPicked](std::span<const str> paths) {
					if (!paths.empty() && contextPtr->IsAlive(field)) {
						contextPtr->SetTextString(field, paths.front());
						if (onPicked) {
							onPicked();
						}
					}
				});
			});
		}

		str TerrainStem(const TerrainAsset& asset) {
			str file = Path(asset.virtualPath).GetFilename();
			const size_t dot = file.find_last_of('.');
			return dot == str::npos ? file : file.substr(0, dot);
		}

		str ProjectFile(std::string_view name) {
			str folder = AssetBrowserOps::GetProjectRootPhysical().ToString();
			if (!folder.empty() && folder.back() != '/') {
				folder += '/';
			}
			return folder + str(name);
		}

		bool IsPNG(const str& file) {
			str lower = file;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
			return lower.ends_with(".png");
		}

		str ImportNotes(bool resampled, u32 tiles) {
			const bool undoable = tiles <= HOT_IMPORT_TILES;
			if (!resampled && undoable) {
				return str();
			}
			return std::format(" ({}{}{})", resampled ? "resampled" : "", resampled && !undoable ? ", " : "", undoable ? "" : "can't be undone");
		}

		bool MeasurePNG(const str& file, u32& outWidth, u32& outHeight) {
			std::ifstream in(fs::path(reinterpret_cast<const char8_t*>(file.c_str())), std::ios::binary);
			u8 head[24] = {};
			if (!in.read(reinterpret_cast<char*>(head), sizeof(head)) || head[1] != 'P' || head[2] != 'N' || head[3] != 'G') {
				return false;
			}
			const auto big = [&head](u32 at) { return (u32{head[at]} << 24) | (u32{head[at + 1]} << 16) | (u32{head[at + 2]} << 8) | u32{head[at + 3]}; };
			outWidth = big(16);
			outHeight = big(20);
			return true;
		}

		str Sentence(str text) {
			if (!text.empty() && text[0] >= 'a' && text[0] <= 'z') {
				text[0] = static_cast<char>(text[0] - 32);
			}
			return text;
		}

		TerrainImpl::TerrainGrid GridOf(const TerrainAsset& asset) {
			TerrainImpl::TerrainGrid grid;
			grid.spacing = asset.spacing;
			grid.heightBase = asset.heightBase;
			grid.heightStep = asset.heightStep;
			grid.tilePages = asset.tilePages;
			return grid;
		}

		void ListTiles(const TerrainAsset& asset, Vector<TileCoord>& out) {
			out.clear();
			for (u32 index = 0; index < asset.GetTileCount(); ++index) {
				TerrainTileRef tile;
				if (asset.GetTile(index, tile)) {
					out.push_back(TileCoord{tile.x, tile.z});
				}
			}
		}

		struct ImportDraft {
			u64 terrain = 0;
			Vector<TileCoord> selection{GetMemoryResource(MemTag::Editor)};
			UI::ElementHandle card;
			UI::ElementHandle file;
			UI::ElementHandle pattern;
			UI::ElementHandle sizes;
			UI::ElementHandle result;
			UI::Widgets::DropdownParts format;
			UI::Widgets::NumberFieldParts header;
			UI::Widgets::NumberFieldParts width;
			UI::Widgets::NumberFieldParts height;
			UI::Widgets::NumberFieldParts zero;
			UI::Widgets::NumberFieldParts full;
			UI::Widgets::NumberFieldParts cornerX;
			UI::Widgets::NumberFieldParts cornerZ;
			HeightImport import;
		};

		void ReadImportFields(UI::Context& context, ImportDraft& draft) {
			draft.import.file = context.IsAlive(draft.file) ? context.GetTextString(draft.file) : str();
			draft.import.raw.headerBytes = static_cast<u32>(std::max(0.0, UI::Widgets::GetNumberFieldValue(context, draft.header)));
			draft.import.raw.width = static_cast<u32>(std::max(0.0, UI::Widgets::GetNumberFieldValue(context, draft.width)));
			draft.import.raw.height = static_cast<u32>(std::max(0.0, UI::Widgets::GetNumberFieldValue(context, draft.height)));
			draft.import.range.zeroMeters = static_cast<f32>(UI::Widgets::GetNumberFieldValue(context, draft.zero));
			draft.import.range.fullMeters = static_cast<f32>(UI::Widgets::GetNumberFieldValue(context, draft.full));
			draft.import.cornerX = static_cast<i32>(std::lround(UI::Widgets::GetNumberFieldValue(context, draft.cornerX)));
			draft.import.cornerZ = static_cast<i32>(std::lround(UI::Widgets::GetNumberFieldValue(context, draft.cornerZ)));
		}

		void ShowImportSizes(UI::Context& context, ImportDraft& draft) {
			ReadImportFields(context, draft);
			Terrain* terrain = TerrainById(draft.terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset || !context.IsAlive(draft.sizes)) {
				return;
			}
			if (draft.import.target == ImportTarget::Folder) {
				const u32 side = TerrainImpl::TileSamples(asset->tilePages);
				context.SetTextString(draft.sizes, std::format("Each file named by Pattern fills its tile of {} by {} samples (more than {} files can't be undone)",
															   GroupedCount(side), GroupedCount(side), HOT_IMPORT_TILES));
				return;
			}
			u32 fileWidth = 0;
			u32 fileHeight = 0;
			str error;
			if (!draft.import.file.empty() && !MeasureHeightFile(draft.import, fileWidth, fileHeight, error)) {
				context.SetTextString(draft.sizes, Sentence(error));
				return;
			}
			Vector<TileCoord> target{GetMemoryResource(MemTag::Editor)};
			if (draft.import.target == ImportTarget::Selection) {
				target.assign(draft.selection.begin(), draft.selection.end());
			} else if (draft.import.target == ImportTarget::Terrain) {
				ListTiles(*asset, target);
			}
			const u32 cells = TERRAIN_PAGE_CELLS * asset->tilePages;
			u32 targetWidth = 0;
			u32 targetHeight = 0;
			u32 under = 0;
			TerrainTools::SampleRect rect;
			if (draft.import.target == ImportTarget::NewTiles) {
				targetWidth = std::max(1u, (std::max(fileWidth, 2u) + cells - 2) / cells) * cells + 1;
				targetHeight = std::max(1u, (std::max(fileHeight, 2u) + cells - 2) / cells) * cells + 1;
			} else if (TileRect(target, asset->tilePages, rect)) {
				targetWidth = static_cast<u32>(rect.lastX - rect.firstX + 1);
				targetHeight = static_cast<u32>(rect.lastZ - rect.firstZ + 1);
				Vector<TileCoord> existing{GetMemoryResource(MemTag::Editor)};
				ListTiles(*asset, existing);
				under = CountTilesUnder(existing, asset->tilePages, rect);
			}
			if (draft.import.file.empty()) {
				context.SetTextString(draft.sizes,
									  std::format("The target has {} by {} samples{}", GroupedCount(targetWidth), GroupedCount(targetHeight), ImportNotes(false, under)));
				return;
			}
			const bool resampled = fileWidth != targetWidth || fileHeight != targetHeight;
			context.SetTextString(draft.sizes, std::format("The file has {} by {} samples, the target {} by {}{}", GroupedCount(fileWidth), GroupedCount(fileHeight),
														   GroupedCount(targetWidth), GroupedCount(targetHeight), ImportNotes(resampled, under)));
		}

		struct ExportDraft {
			u64 terrain = 0;
			Vector<TileCoord> selection{GetMemoryResource(MemTag::Editor)};
			UI::ElementHandle file;
			UI::ElementHandle result;
			UI::Widgets::NumberFieldParts zero;
			UI::Widgets::NumberFieldParts full;
			HeightExport out;
		};

		struct WeightDraft {
			u64 terrain = 0;
			Vector<TileCoord> selection{GetMemoryResource(MemTag::Editor)};
			UI::ElementHandle file;
			UI::ElementHandle sizes;
			UI::ElementHandle result;
			Vector<str> layerNames{GetMemoryResource(MemTag::Editor)};
			Vector<std::string_view> layerItems{GetMemoryResource(MemTag::Editor)};
			WeightExchange exchange;
		};

		void FillLayerNames(const TerrainAsset& asset, WeightDraft& draft) {
			Vector<Guid> layers{GetMemoryResource(MemTag::Editor)};
			ListLayers(asset, layers);
			for (u32 at = 0; at < layers.size(); ++at) {
				draft.layerNames.push_back(std::format("{} {}", at + 1, LayerName(layers[at])));
			}
			for (const str& name : draft.layerNames) {
				draft.layerItems.push_back(name);
			}
		}

		str SelectionText(std::span<const TileCoord> selection) {
			return selection.empty() ? str("the whole terrain") : selection.size() == 1 ? std::format("the tile {}, {}", selection[0].x, selection[0].z)
																						: std::format("{} selected tiles", selection.size());
		}

		void ShowWeightSizes(UI::Context& context, WeightDraft& draft) {
			Terrain* terrain = TerrainById(draft.terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			if (!asset || !context.IsAlive(draft.sizes)) {
				return;
			}
			Vector<TileCoord> existing{GetMemoryResource(MemTag::Editor)};
			ListTiles(*asset, existing);
			TerrainTools::SampleRect rect;
			if (!TileRect(draft.selection.empty() ? std::span<const TileCoord>(existing) : std::span<const TileCoord>(draft.selection), asset->tilePages, rect)) {
				return;
			}
			const u32 targetWidth = static_cast<u32>(rect.lastX - rect.firstX + 1);
			const u32 targetHeight = static_cast<u32>(rect.lastZ - rect.firstZ + 1);
			const u32 under = CountTilesUnder(existing, asset->tilePages, rect);
			const str file = context.IsAlive(draft.file) ? context.GetTextString(draft.file) : str();
			u32 fileWidth = 0;
			u32 fileHeight = 0;
			if (file.empty() || !MeasurePNG(file, fileWidth, fileHeight)) {
				context.SetTextString(draft.sizes,
									  std::format("The target has {} by {} samples{}", GroupedCount(targetWidth), GroupedCount(targetHeight), ImportNotes(false, under)));
				return;
			}
			const bool resampled = fileWidth != targetWidth || fileHeight != targetHeight;
			context.SetTextString(draft.sizes, std::format("The file has {} by {} samples, the target {} by {}{}", GroupedCount(fileWidth), GroupedCount(fileHeight),
														   GroupedCount(targetWidth), GroupedCount(targetHeight), ImportNotes(resampled, under)));
		}

		struct GridDraft {
			u64 terrain = 0;
			UI::ElementHandle plan;
			UI::Widgets::NumberFieldParts spacing;
			UI::Widgets::NumberFieldParts lowest;
			u32 range = 0;
			u32 resolution = 0;
		};

		bool ReadGrid(UI::Context& context, const GridDraft& draft, TerrainImpl::TerrainGrid& out) {
			const f64 spacing = UI::Widgets::GetNumberFieldValue(context, draft.spacing);
			if (!(spacing >= 0.01 && spacing <= 1024.0)) {
				return false;
			}
			out.spacing = static_cast<f32>(spacing);
			out.heightBase = static_cast<f32>(UI::Widgets::GetNumberFieldValue(context, draft.lowest));
			out.heightStep = static_cast<f32>(RANGE_METERS[std::min<u32>(draft.range, static_cast<u32>(std::size(RANGE_METERS)) - 1)] / STEPS);
			out.tilePages = RESOLUTION_PAGES[std::min<u32>(draft.resolution, static_cast<u32>(std::size(RESOLUTION_PAGES)) - 1)];
			return true;
		}

		void ShowGridPlan(UI::Context& context, const GridDraft& draft) {
			Terrain* terrain = TerrainById(draft.terrain);
			const TerrainAsset* asset = terrain ? terrain->GetAsset().Get() : nullptr;
			TerrainImpl::TerrainGrid grid;
			if (!asset || !context.IsAlive(draft.plan)) {
				return;
			}
			if (!ReadGrid(context, draft, grid)) {
				context.SetTextString(draft.plan, "Spacing should be from 0.01 m to 1,024 m");
				return;
			}
			Vector<TileCoord> tiles{GetMemoryResource(MemTag::Editor)};
			ListTiles(*asset, tiles);
			Vector<TileCoord> planned{GetMemoryResource(MemTag::Editor)};
			TerrainTools::GridTilesCovering(GridOf(*asset), tiles, grid, planned);
			const u32 side = TerrainImpl::TileSamples(grid.tilePages);
			const f32 top = grid.heightBase + grid.heightStep * 65535.0f;
			context.SetTextString(draft.plan, std::format("{} tile(s) of {} by {} samples replace the {} tile(s) now, with heights from {:g} m to {:g} m",
														  GroupedCount(planned.size()), GroupedCount(side), GroupedCount(side), GroupedCount(tiles.size()), grid.heightBase, top));
		}

		u32 NearestRange(f32 heightStep) {
			const f32 meters = static_cast<f32>(heightStep * STEPS);
			u32 best = 0;
			for (u32 at = 1; at < std::size(RANGE_METERS); ++at) {
				if (std::abs(RANGE_METERS[at] - meters) < std::abs(RANGE_METERS[best] - meters)) {
					best = at;
				}
			}
			return best;
		}

		u32 ResolutionIndex(u32 tilePages) {
			for (u32 at = 0; at < std::size(RESOLUTION_PAGES); ++at) {
				if (RESOLUTION_PAGES[at] == tilePages) {
					return at;
				}
			}
			return static_cast<u32>(std::size(RESOLUTION_PAGES)) - 1;
		}

	} // anonymous namespace

	void OpenImportHeights(UI::Context& context, u64 terrain, std::span<const TileCoord> selection) {
		Terrain* found = TerrainById(terrain);
		const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr;
		if (!asset) {
			return;
		}
		auto draft = std::make_shared<ImportDraft>();
		draft->terrain = terrain;
		draft->selection.assign(selection.begin(), selection.end());
		draft->import.target = selection.empty() ? ImportTarget::Terrain : ImportTarget::Selection;
		const TerrainTools::HeightRange range = TerrainTools::TerrainRange(GridOf(*asset));
		UI::Context* contextPtr = &context;
		UI::ElementHandle card = OpenCard(context, "Import Heights");
		draft->card = card;
		draft->file = TextRow(context, card, "File", "RAW file of 8/16 bits, or a PNG of 16 bits gray", "");
		BrowseButton(context, draft->file, [contextPtr, draft]() {
			draft->import.format = IsPNG(contextPtr->GetTextString(draft->file)) ? HeightFormat::PNG : HeightFormat::Raw;
			ShowImportSizes(*contextPtr, *draft);
		});
		context.Events(draft->file).onTextCommit = [contextPtr, draft](std::string_view text) {
			draft->import.format = IsPNG(str(text)) ? HeightFormat::PNG : HeightFormat::Raw;
			ShowImportSizes(*contextPtr, *draft);
		};
		draft->format = ChoiceRow(context, card, "Format", "RAW or PNG (chosen from the file's name)", Formats, 0, [contextPtr, draft](u32 index) {
			draft->import.format = index == 1 ? HeightFormat::PNG : HeightFormat::Raw;
			ShowImportSizes(*contextPtr, *draft);
		});
		const auto resized = [contextPtr, draft](f64) { ShowImportSizes(*contextPtr, *draft); };
		draft->header = NumberRow(context, card, "Header Bytes", "Bytes skipped at the file's start", 0.0, 0, resized);
		draft->width = NumberRow(context, card, "Width", "Samples per row (0 to work it out from a square RAW's length)", 0.0, 0, resized);
		draft->height = NumberRow(context, card, "Height", "Rows (0 to work it out from a square RAW's length)", 0.0, 0, resized);
		ChoiceRow(context, card, "Bits", "Bits per RAW sample", Bits, 0, [draft](u32 index) { draft->import.raw.bits = index == 1 ? 8u : 16u; });
		ChoiceRow(context, card, "Byte Order", "Byte order of 16 bit RAW samples", Orders, 0,
				  [draft](u32 index) { draft->import.raw.order = index == 1 ? TerrainTools::ByteOrder::Big : TerrainTools::ByteOrder::Little; });
		CheckRow(context, card, "Flip Vertically", "File's 1st row is the terrain's lowest z when off", false, [draft](bool value) { draft->import.raw.flip = value; });
		draft->zero = NumberRow(context, card, "0 Means", "Height in meters of a file sample of 0", range.zeroMeters, 2);
		draft->full = NumberRow(context, card, "65,535 Means", "Height in meters of a file sample of 65,535", range.fullMeters, 2);
		ChoiceRow(context, card, "Target", "Tiles written (the selection, all tiles, new tiles from a corner tile, or a file per tile)", Targets,
				  static_cast<u32>(draft->import.target), [contextPtr, draft](u32 index) {
					  draft->import.target = static_cast<ImportTarget>(std::min(index, 3u));
					  ShowImportSizes(*contextPtr, *draft);
				  });
		draft->pattern = TextRow(context, card, "Pattern", "File names of a folder's tiles ({x}/{z} = the tile's place)", TilePattern);
		draft->cornerX = NumberRow(context, card, "Corner X", "Lowest x of new tiles", 0.0, 0);
		draft->cornerZ = NumberRow(context, card, "Corner Z", "Lowest z of new tiles", 0.0, 0);
		draft->sizes = Line(context, card, ColorToken::TextDim);
		draft->result = Line(context, card, ColorToken::Text);
		UI::ElementHandle buttons = ButtonRow(context, card);
		AddButton(context, buttons, "Close", [contextPtr, card]() { contextPtr->ClosePopup(card); });
		AddButton(context, buttons, "Import", [contextPtr, draft]() {
			ReadImportFields(*contextPtr, *draft);
			Terrain* live = TerrainById(draft->terrain);
			str summary;
			if (!live) {
				summary = "The terrain is gone";
			} else if (draft->import.file.empty()) {
				summary = "Choose a file to import";
			} else if (draft->import.target == ImportTarget::Folder) {
				std::error_code ec;
				const fs::path chosen(reinterpret_cast<const char8_t*>(draft->import.file.c_str()));
				const fs::path folder = fs::is_directory(chosen, ec) ? chosen : chosen.parent_path();
				const str pattern = contextPtr->IsAlive(draft->pattern) ? contextPtr->GetTextString(draft->pattern) : str(TilePattern);
				ImportTiledHeights(*live, str(reinterpret_cast<const char*>(folder.u8string().c_str())), pattern, draft->import, summary);
			} else {
				ImportHeights(*live, draft->selection, draft->import, summary);
			}
			if (contextPtr->IsAlive(draft->result)) {
				contextPtr->SetTextString(draft->result, Sentence(summary));
			}
		});
		context.OpenPopup(card, {}, DIALOG_FLAGS);
		ShowImportSizes(context, *draft);
	}

	void OpenExportHeights(UI::Context& context, u64 terrain, std::span<const TileCoord> selection) {
		Terrain* found = TerrainById(terrain);
		const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr;
		if (!asset) {
			return;
		}
		auto draft = std::make_shared<ExportDraft>();
		draft->terrain = terrain;
		draft->selection.assign(selection.begin(), selection.end());
		draft->out.range = TerrainTools::TerrainRange(GridOf(*asset));
		UI::Context* contextPtr = &context;
		UI::ElementHandle card = OpenCard(context, "Export Heights");
		draft->file = TextRow(context, card, "File", "Path ending in .raw/.png", ProjectFile(TerrainStem(*asset) + ".raw"));
		ChoiceRow(context, card, "Format", "RAW of 16 bits or PNG of 16 bits gray", Formats, 0,
				  [draft](u32 index) { draft->out.format = index == 1 ? HeightFormat::PNG : HeightFormat::Raw; });
		ChoiceRow(context, card, "Byte Order", "Byte order of RAW samples", Orders, 0,
				  [draft](u32 index) { draft->out.order = index == 1 ? TerrainTools::ByteOrder::Big : TerrainTools::ByteOrder::Little; });
		CheckRow(context, card, "Flip Vertically", "File's 1st row is the terrain's lowest z when off", false, [draft](bool value) { draft->out.flip = value; });
		draft->zero = NumberRow(context, card, "0 Means", "Height in meters written as 0", draft->out.range.zeroMeters, 2);
		draft->full = NumberRow(context, card, "65,535 Means", "Height in meters written as 65,535", draft->out.range.fullMeters, 2);
		CheckRow(context, card, "One File per Tile", "1 file per tile, named x<x>_z<z> next to File", false, [draft](bool value) { draft->out.eachTile = value; });
		UI::ElementHandle what = Line(context, card, ColorToken::TextDim);
		context.SetTextString(what, std::format("Exports {}", SelectionText(selection)));
		draft->result = Line(context, card, ColorToken::Text);
		UI::ElementHandle buttons = ButtonRow(context, card);
		AddButton(context, buttons, "Close", [contextPtr, card]() { contextPtr->ClosePopup(card); });
		AddButton(context, buttons, "Export", [contextPtr, draft]() {
			draft->out.file = contextPtr->IsAlive(draft->file) ? contextPtr->GetTextString(draft->file) : str();
			draft->out.range.zeroMeters = static_cast<f32>(UI::Widgets::GetNumberFieldValue(*contextPtr, draft->zero));
			draft->out.range.fullMeters = static_cast<f32>(UI::Widgets::GetNumberFieldValue(*contextPtr, draft->full));
			Terrain* live = TerrainById(draft->terrain);
			str summary = "The terrain is gone";
			if (live) {
				ExportHeights(*live, draft->selection, draft->out, summary);
			}
			if (contextPtr->IsAlive(draft->result)) {
				contextPtr->SetTextString(draft->result, Sentence(summary));
			}
		});
		context.OpenPopup(card, {}, DIALOG_FLAGS);
	}

	void OpenImportWeights(UI::Context& context, u64 terrain, std::span<const TileCoord> selection) {
		Terrain* found = TerrainById(terrain);
		const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr;
		if (!asset) {
			return;
		}
		auto draft = std::make_shared<WeightDraft>();
		draft->terrain = terrain;
		draft->selection.assign(selection.begin(), selection.end());
		FillLayerNames(*asset, *draft);
		UI::Context* contextPtr = &context;
		UI::ElementHandle card = OpenCard(context, "Import Weights");
		draft->file = TextRow(context, card, "File", "PNG of 8 bits (gray for 1 layer, RGBA for 4)", "");
		BrowseButton(context, draft->file, [contextPtr, draft]() { ShowWeightSizes(*contextPtr, *draft); });
		context.Events(draft->file).onTextCommit = [contextPtr, draft](std::string_view) { ShowWeightSizes(*contextPtr, *draft); };
		ChoiceRow(context, card, "Layers", "Layers in the file", LayerCounts, 0, [draft](u32 index) { draft->exchange.layers = index == 1 ? 4u : 1u; });
		ChoiceRow(context, card, "First Layer", "Terrain layer of the file's 1st channel", draft->layerItems, 0,
				  [draft](u32 index) { draft->exchange.firstLayer = static_cast<u16>(index); });
		CheckRow(context, card, "Flip Vertically", "File's 1st row is the terrain's lowest z when off", false, [draft](bool value) { draft->exchange.flip = value; });
		UI::ElementHandle what = Line(context, card, ColorToken::TextDim);
		context.SetTextString(what, std::format("Imports into {} (the other layers scaled to fill)", SelectionText(selection)));
		draft->sizes = Line(context, card, ColorToken::TextDim);
		ShowWeightSizes(context, *draft);
		draft->result = Line(context, card, ColorToken::Text);
		UI::ElementHandle buttons = ButtonRow(context, card);
		AddButton(context, buttons, "Close", [contextPtr, card]() { contextPtr->ClosePopup(card); });
		AddButton(context, buttons, "Import", [contextPtr, draft]() {
			draft->exchange.file = contextPtr->IsAlive(draft->file) ? contextPtr->GetTextString(draft->file) : str();
			Terrain* live = TerrainById(draft->terrain);
			str summary = "The terrain is gone";
			if (live) {
				ImportWeights(*live, draft->selection, draft->exchange, summary);
			}
			if (contextPtr->IsAlive(draft->result)) {
				contextPtr->SetTextString(draft->result, Sentence(summary));
			}
		});
		context.OpenPopup(card, {}, DIALOG_FLAGS);
	}

	void OpenExportWeights(UI::Context& context, u64 terrain, std::span<const TileCoord> selection) {
		Terrain* found = TerrainById(terrain);
		const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr;
		if (!asset) {
			return;
		}
		auto draft = std::make_shared<WeightDraft>();
		draft->terrain = terrain;
		draft->selection.assign(selection.begin(), selection.end());
		FillLayerNames(*asset, *draft);
		UI::Context* contextPtr = &context;
		UI::ElementHandle card = OpenCard(context, "Export Weights");
		draft->file = TextRow(context, card, "File", "Path ending in .png", ProjectFile(TerrainStem(*asset) + " Weights.png"));
		ChoiceRow(context, card, "Layers", "Layers written (1 as gray, 4 as RGBA)", LayerCounts, 0, [draft](u32 index) { draft->exchange.layers = index == 1 ? 4u : 1u; });
		ChoiceRow(context, card, "First Layer", "Terrain layer of the file's 1st channel", draft->layerItems, 0,
				  [draft](u32 index) { draft->exchange.firstLayer = static_cast<u16>(index); });
		CheckRow(context, card, "Flip Vertically", "File's 1st row is the terrain's lowest z when off", false, [draft](bool value) { draft->exchange.flip = value; });
		UI::ElementHandle what = Line(context, card, ColorToken::TextDim);
		context.SetTextString(what, std::format("Exports {}", SelectionText(selection)));
		draft->result = Line(context, card, ColorToken::Text);
		UI::ElementHandle buttons = ButtonRow(context, card);
		AddButton(context, buttons, "Close", [contextPtr, card]() { contextPtr->ClosePopup(card); });
		AddButton(context, buttons, "Export", [contextPtr, draft]() {
			draft->exchange.file = contextPtr->IsAlive(draft->file) ? contextPtr->GetTextString(draft->file) : str();
			Terrain* live = TerrainById(draft->terrain);
			str summary = "The terrain is gone";
			if (live) {
				ExportWeights(*live, draft->selection, draft->exchange, summary);
			}
			if (contextPtr->IsAlive(draft->result)) {
				contextPtr->SetTextString(draft->result, Sentence(summary));
			}
		});
		context.OpenPopup(card, {}, DIALOG_FLAGS);
	}

	void OpenChangeGrid(UI::Context& context, u64 terrain) {
		Terrain* found = TerrainById(terrain);
		const TerrainAsset* asset = found ? found->GetAsset().Get() : nullptr;
		if (!asset) {
			return;
		}
		auto draft = std::make_shared<GridDraft>();
		draft->terrain = terrain;
		draft->range = NearestRange(asset->heightStep);
		draft->resolution = ResolutionIndex(asset->tilePages);
		UI::Context* contextPtr = &context;
		UI::ElementHandle card = OpenCard(context, "Change Grid");
		draft->spacing = NumberRow(context, card, "Spacing", "Meters between samples", asset->spacing, 3, [contextPtr, draft](f64) { ShowGridPlan(*contextPtr, *draft); });
		ChoiceRow(context, card, "Height Range", "Heights from Lowest Height to Lowest Height + this", Ranges, draft->range, [contextPtr, draft](u32 index) {
			draft->range = index;
			ShowGridPlan(*contextPtr, *draft);
		});
		draft->lowest = NumberRow(context, card, "Lowest Height", "Height in meters of a sample of 0", asset->heightBase, 2,
								  [contextPtr, draft](f64) { ShowGridPlan(*contextPtr, *draft); });
		ChoiceRow(context, card, "Tile Resolution", "Cells per tile side", Resolutions, draft->resolution, [contextPtr, draft](u32 index) {
			draft->resolution = index;
			ShowGridPlan(*contextPtr, *draft);
		});
		draft->plan = Line(context, card, ColorToken::TextDim);
		UI::ElementHandle buttons = ButtonRow(context, card);
		AddButton(context, buttons, "Cancel", [contextPtr, card]() { contextPtr->ClosePopup(card); });
		AddButton(context, buttons, "Change Grid (cannot be undone)", [contextPtr, card, draft]() {
			TerrainImpl::TerrainGrid grid;
			Terrain* live = TerrainById(draft->terrain);
			if (!live || !ReadGrid(*contextPtr, *draft, grid)) {
				return;
			}
			StartChangeGrid(*live, grid);
			contextPtr->ClosePopup(card);
		});
		context.OpenPopup(card, {}, DIALOG_FLAGS);
		ShowGridPlan(context, *draft);
	}

} // namespace Shalltear::TerrainEditor
