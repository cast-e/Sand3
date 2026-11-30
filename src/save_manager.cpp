#include "save_manager.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#include "config_manager.hpp"
#include "grid.hpp"
#include "miniz.h"
#include "set_manager.hpp"
#include "sha256.hpp"
#include "ui.hpp"
#include "undo_manager.hpp"
#include "window.hpp"
#include "workshop_cache.hpp"
#include "workshop_client.hpp"

std::string SaveManager::compute_file_hash(const std::string& filepath) {
	std::ifstream in(std::filesystem::path(filepath), std::ios::binary);
	if (!in.is_open())
		return "";
	std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (bytes.empty())
		return "";
	return sha256(bytes.data(), bytes.size());
}

constexpr uint32_t SAVE_MAGIC = 0x53334346;

static uint8_t compute_mat_pack_bits(MaterialID max_mat) {
	if (max_mat <= 1)
		return 1;
	if (max_mat <= 3)
		return 2;
	if (max_mat <= 15)
		return 4;
	if (max_mat <= 255)
		return 8;
	return 16;
}

static void pack_materials_buffer(const std::vector<Cell>& cells, size_t N, uint8_t mat_pack_bits,
								  std::vector<uint8_t>& mat_buffer) {
	switch (mat_pack_bits) {
		case 1: {
			mat_buffer.assign((N + 7) / 8, 0);
			for (size_t i = 0; i < N; ++i) {
				MaterialID m = cells[i].material;
				mat_buffer[i >> 3] |= static_cast<uint8_t>((m & 1u) << (i & 7));
			}
			break;
		}
		case 2: {
			mat_buffer.assign((N + 3) / 4, 0);
			for (size_t i = 0; i < N; ++i) {
				MaterialID m = cells[i].material;
				mat_buffer[i >> 2] |= static_cast<uint8_t>((m & 3u) << ((i & 3) * 2));
			}
			break;
		}
		case 4: {
			mat_buffer.assign((N + 1) / 2, 0);
			for (size_t i = 0; i < N; ++i) {
				MaterialID m = cells[i].material;
				mat_buffer[i >> 1] |= static_cast<uint8_t>((m & 15u) << ((i & 1) * 4));
			}
			break;
		}
		case 8: {
			mat_buffer.resize(N);
			for (size_t i = 0; i < N; ++i) {
				mat_buffer[i] = static_cast<uint8_t>(cells[i].material & 0xFFu);
			}
			break;
		}
		default: {
			mat_buffer.resize(N * 2);
			for (size_t i = 0; i < N; ++i) {
				MaterialID m = cells[i].material;
				mat_buffer[i * 2] = static_cast<uint8_t>(m & 0xFFu);
				mat_buffer[i * 2 + 1] = static_cast<uint8_t>((m >> 8) & 0xFFu);
			}
			break;
		}
	}
}

static bool write_cells_file(const std::string& filepath, const std::string& current_set,
							 const std::vector<Cell>& cells, uint32_t width, uint32_t height,
							 CompressionQuality quality, uint8_t attr_count = Grid::get_attr_count()) {
	std::ofstream file(filepath, std::ios::binary);
	if (!file.is_open())
		return false;

	file << current_set << "\n";

	size_t N = static_cast<size_t>(width) * height;
	if (cells.size() < N) {
		return false;
	}

	MaterialID max_mat = 0;
	bool has_attr = false;
	for (size_t i = 0; i < N; ++i) {
		MaterialID m = cells[i].material;
		if (m > max_mat) {
			max_mat = m;
		}
		if (!has_attr && attr_count > 0) {
			for (uint8_t a = 0; a < attr_count; ++a) {
				if (cells[i].attrs[a] != 0.0f) {
					has_attr = true;
					break;
				}
			}
		}
	}

	const uint8_t mat_pack_bits = compute_mat_pack_bits(max_mat);
	std::vector<uint8_t> mat_buffer;
	pack_materials_buffer(cells, N, mat_pack_bits, mat_buffer);

	int deflate_level = MZ_DEFAULT_LEVEL;
	if (quality == CompressionQuality::Low) {
		deflate_level = MZ_BEST_SPEED;
	} else if (quality == CompressionQuality::High) {
		deflate_level = MZ_BEST_COMPRESSION;
	}

	mz_ulong mat_bound = mz_compressBound(static_cast<mz_ulong>(mat_buffer.size()));
	std::vector<uint8_t> mat_compressed(mat_bound);
	mz_ulong mat_comp_size = mat_bound;
	if (mz_compress2(mat_compressed.data(), &mat_comp_size, mat_buffer.data(), static_cast<mz_ulong>(mat_buffer.size()),
					 deflate_level) != MZ_OK) {
		return false;
	}
	mat_compressed.resize(mat_comp_size);

	std::vector<uint8_t> attr_compressed;
	uint8_t flags = 0;
	if (has_attr && attr_count > 0) {
		flags |= 1;
		std::vector<float> raw_attrs(N * attr_count);
		for (size_t i = 0; i < N; ++i) {
			float* dst = &raw_attrs[i * attr_count];
			for (uint8_t a = 0; a < attr_count; ++a) {
				dst[a] = cells[i].attrs[a];
			}
		}
		const size_t raw_attr_bytes = raw_attrs.size() * sizeof(float);

		if (quality == CompressionQuality::Low) {
			flags |= 2;
			attr_compressed.resize(raw_attr_bytes);
			std::memcpy(attr_compressed.data(), raw_attrs.data(), raw_attr_bytes);
		} else {
			mz_ulong attr_bound = mz_compressBound(static_cast<mz_ulong>(raw_attr_bytes));
			attr_compressed.resize(attr_bound);
			mz_ulong a_comp_size = attr_bound;
			if (mz_compress2(attr_compressed.data(), &a_comp_size, reinterpret_cast<const uint8_t*>(raw_attrs.data()),
							 static_cast<mz_ulong>(raw_attr_bytes), deflate_level) != MZ_OK) {
				return false;
			}
			attr_compressed.resize(a_comp_size);
		}
	}

	uint32_t magic = SAVE_MAGIC;
	uint16_t version = 3;
	uint8_t quality_u8 = static_cast<uint8_t>(quality);
	uint32_t m_size = static_cast<uint32_t>(mat_compressed.size());
	uint32_t a_size = static_cast<uint32_t>(attr_compressed.size());
	uint8_t meta[4] = {mat_pack_bits, attr_count, 0, 0};

	file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
	file.write(reinterpret_cast<const char*>(&version), sizeof(version));
	file.write(reinterpret_cast<const char*>(&quality_u8), sizeof(quality_u8));
	file.write(reinterpret_cast<const char*>(&flags), sizeof(flags));
	file.write(reinterpret_cast<const char*>(&width), sizeof(width));
	file.write(reinterpret_cast<const char*>(&height), sizeof(height));
	file.write(reinterpret_cast<const char*>(&m_size), sizeof(m_size));
	file.write(reinterpret_cast<const char*>(&a_size), sizeof(a_size));
	file.write(reinterpret_cast<const char*>(meta), sizeof(meta));

	file.write(reinterpret_cast<const char*>(mat_compressed.data()), static_cast<int>(m_size));
	if (a_size > 0) {
		file.write(reinterpret_cast<const char*>(attr_compressed.data()), static_cast<int>(a_size));
	}
	return file.good();
}

struct RawCellsFile {
	std::string loaded_set;
	uint32_t width = 0;
	uint32_t height = 0;
	uint8_t saved_attr_count = 0;
	bool has_attrs = false;
	std::vector<MaterialID> materials;
	std::vector<float> attrs;
};

static bool read_raw_cells_file(const std::string& filepath, RawCellsFile& out) {
	std::ifstream file(filepath, std::ios::binary);
	if (!file.is_open())
		return false;

	std::string set_line;
	if (!std::getline(file, set_line))
		return false;
	while (!set_line.empty() && (set_line.back() == '\r' || set_line.back() == '\n' || set_line.back() == ' ')) {
		set_line.pop_back();
	}
	out.loaded_set = set_line;

	uint32_t magic = 0;
	file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
	if (!file || magic != SAVE_MAGIC)
		return false;

	uint16_t version = 0;
	uint8_t quality_u8 = 0, flags = 0;
	file.read(reinterpret_cast<char*>(&version), sizeof(version));
	file.read(reinterpret_cast<char*>(&quality_u8), sizeof(quality_u8));
	file.read(reinterpret_cast<char*>(&flags), sizeof(flags));
	file.read(reinterpret_cast<char*>(&out.width), sizeof(out.width));
	file.read(reinterpret_cast<char*>(&out.height), sizeof(out.height));
	if (!file || out.width == 0 || out.height == 0)
		return false;

	uint32_t mat_comp_size = 0, attr_comp_size = 0;
	file.read(reinterpret_cast<char*>(&mat_comp_size), sizeof(mat_comp_size));
	file.read(reinterpret_cast<char*>(&attr_comp_size), sizeof(attr_comp_size));
	if (!file || mat_comp_size == 0)
		return false;

	uint8_t meta[4] = {8, 0, 0, 0};
	if (version >= 2) {
		file.read(reinterpret_cast<char*>(meta), sizeof(meta));
		if (!file)
			return false;
	}
	const uint8_t mat_pack_bits = meta[0];
	out.saved_attr_count = std::min<uint8_t>(meta[1], static_cast<uint8_t>(MAX_ATTRIBUTES));

	const size_t N = static_cast<size_t>(out.width) * out.height;
	size_t expected_mat_bytes = N;
	if (mat_pack_bits == 1)
		expected_mat_bytes = (N + 7) / 8;
	else if (mat_pack_bits == 2)
		expected_mat_bytes = (N + 3) / 4;
	else if (mat_pack_bits == 4)
		expected_mat_bytes = (N + 1) / 2;
	else if (mat_pack_bits == 16)
		expected_mat_bytes = N * 2;

	std::vector<uint8_t> mat_compressed(mat_comp_size);
	file.read(reinterpret_cast<char*>(mat_compressed.data()), mat_comp_size);
	if (!file)
		return false;

	std::vector<uint8_t> uncompressed_mats(expected_mat_bytes);
	mz_ulong uncomp_mat_len = static_cast<mz_ulong>(expected_mat_bytes);
	if (mz_uncompress(uncompressed_mats.data(), &uncomp_mat_len, mat_compressed.data(), mat_comp_size) != MZ_OK ||
		uncomp_mat_len != expected_mat_bytes) {
		return false;
	}

	out.materials.resize(N);
	switch (mat_pack_bits) {
		case 1:
			for (size_t i = 0; i < N; ++i) {
				out.materials[i] = static_cast<MaterialID>((uncompressed_mats[i >> 3] >> (i & 7)) & 1u);
			}
			break;
		case 2:
			for (size_t i = 0; i < N; ++i) {
				out.materials[i] = static_cast<MaterialID>((uncompressed_mats[i >> 2] >> ((i & 3) * 2)) & 3u);
			}
			break;
		case 4:
			for (size_t i = 0; i < N; ++i) {
				out.materials[i] = static_cast<MaterialID>((uncompressed_mats[i >> 1] >> ((i & 1) * 4)) & 15u);
			}
			break;
		case 16:
			for (size_t i = 0; i < N; ++i) {
				out.materials[i] = static_cast<MaterialID>(uncompressed_mats[i * 2]) |
								   (static_cast<MaterialID>(uncompressed_mats[i * 2 + 1]) << 8);
			}
			break;
		default:
			for (size_t i = 0; i < N; ++i) {
				out.materials[i] = static_cast<MaterialID>(uncompressed_mats[i]);
			}
			break;
	}

	out.has_attrs = false;
	out.attrs.clear();
	if ((flags & 1) && attr_comp_size > 0 && version >= 3 && out.saved_attr_count > 0) {
		std::vector<uint8_t> attr_compressed(attr_comp_size);
		file.read(reinterpret_cast<char*>(attr_compressed.data()), attr_comp_size);
		if (!file)
			return false;

		const size_t expected_floats = N * out.saved_attr_count;
		const size_t expected_attr_bytes = expected_floats * sizeof(float);
		out.attrs.resize(expected_floats);

		if (flags & 2) {
			if (attr_comp_size != expected_attr_bytes)
				return false;
			std::memcpy(out.attrs.data(), attr_compressed.data(), expected_attr_bytes);
		} else {
			mz_ulong uncomp_attr_len = static_cast<mz_ulong>(expected_attr_bytes);
			if (mz_uncompress(reinterpret_cast<uint8_t*>(out.attrs.data()), &uncomp_attr_len, attr_compressed.data(),
							  attr_comp_size) != MZ_OK ||
				uncomp_attr_len != expected_attr_bytes) {
				return false;
			}
		}
		out.has_attrs = true;
	}
	return true;
}

static void unpack_raw_cells(const RawCellsFile& raw, std::vector<Cell>& out_cells) {
	const size_t N = raw.materials.size();
	const uint8_t cur_ac = Grid::get_attr_count();
	out_cells.assign(N, Cell{});

	if (!raw.has_attrs || cur_ac == 0 || raw.saved_attr_count == 0) {
		for (size_t i = 0; i < N; ++i) {
			out_cells[i].material = raw.materials[i];
		}
		return;
	}

	const uint8_t copy_ac = std::min(cur_ac, raw.saved_attr_count);
	for (size_t i = 0; i < N; ++i) {
		Cell& c = out_cells[i];
		c.material = raw.materials[i];
		const float* src = &raw.attrs[i * raw.saved_attr_count];
		for (uint8_t a = 0; a < copy_ac; ++a) {
			c.set_attr_f(a, src[a]);
		}
	}
}

static bool read_cells_file(const std::string& filepath, std::string& loaded_set, std::vector<Cell>& out_cells,
							uint32_t& out_width, uint32_t& out_height) {
	RawCellsFile raw;
	if (!read_raw_cells_file(filepath, raw)) {
		return false;
	}
	loaded_set = raw.loaded_set;
	out_width = raw.width;
	out_height = raw.height;
	unpack_raw_cells(raw, out_cells);
	return true;
}

void SaveManager::save_session_state() {
	auto& cfg = ConfigManager::get_config();
	std::string current_set = SetManager::get_current_set();
	if (current_set.empty()) {
		return;
	}
	std::string session_file = "./sets/.session_state.save";
	std::error_code ec;
	std::filesystem::create_directories("./sets", ec);

	if (Grid::get_processing_mode() == ProcessingMode::GPU) {
		Grid::sync_from_gpu();
	}
	std::vector<Cell> cells = Grid::get_all_cells_full();
	bool ok = write_cells_file(session_file, current_set, cells, Grid::get_width(), Grid::get_height(),
							   CompressionQuality::Low);
	if (ok) {
		cfg.last_session_set = current_set;
		auto save_files = get_save_files(current_set);
		if (UI::selected_save_id >= 0 && UI::selected_save_id < static_cast<int>(save_files.size())) {
			cfg.last_session_save = save_files[UI::selected_save_id].filename;
		} else {
			cfg.last_session_save = "";
		}
		cfg.has_saved_session = true;
		cfg.last_session_width = Grid::get_width();
		cfg.last_session_height = Grid::get_height();
		ConfigManager::save();
	}
}

bool SaveManager::restore_session_state() {
	auto& cfg = ConfigManager::get_config();
	std::string session_file = "./sets/.session_state.save";
	if (!std::filesystem::exists(session_file)) {
		return false;
	}
	std::string loaded_set;
	bool ok = load_from_file(session_file, "", loaded_set, LoadPlacement::ResizeGrid);
	if (ok) {
		if (!cfg.last_session_save.empty()) {
			auto save_files = get_save_files(SetManager::get_current_set());
			for (size_t i = 0; i < save_files.size(); ++i) {
				if (save_files[i].filename == cfg.last_session_save) {
					UI::selected_save_id = static_cast<int>(i);
					break;
				}
			}
		}
		return true;
	}
	return false;
}

void SaveManager::clear_session_state() {
	auto& cfg = ConfigManager::get_config();
	cfg.has_saved_session = false;
	cfg.last_session_set = "";
	cfg.last_session_save = "";
	cfg.last_session_width = 0;
	cfg.last_session_height = 0;
	std::error_code ec;
	std::filesystem::remove("./sets/.session_state.save", ec);
	ConfigManager::save();
}

std::string SaveManager::get_saves_directory(const std::string& current_set) {
	return "./sets/" + current_set + "/saves/";
}

bool SaveManager::save_to_file(const std::string& name, const std::string& current_set, CompressionQuality quality) {
	std::string saves_dir = get_saves_directory(current_set);
	std::error_code ec;
	std::filesystem::create_directories(saves_dir, ec);
	std::string filename = name;
	if (filename.length() < 5 || filename.substr(filename.length() - 5) != ".save") {
		filename += ".save";
	}
	std::string filepath = saves_dir + filename;

	if (Grid::get_processing_mode() == ProcessingMode::GPU) {
		Grid::sync_from_gpu();
	}
	std::vector<Cell> cells = Grid::get_all_cells_full();
	return write_cells_file(filepath, current_set, cells, Grid::get_width(), Grid::get_height(), quality);
}

void SaveManager::save_to_file_async(const std::string& name, const std::string& current_set,
									 CompressionQuality quality, const std::function<void(bool success)>& callback) {
	Window::increment_busy();

	std::string saves_dir = get_saves_directory(current_set);
	std::error_code ec;
	std::filesystem::create_directories(saves_dir, ec);
	std::string filename = name;
	if (filename.length() < 5 || filename.substr(filename.length() - 5) != ".save") {
		filename += ".save";
	}
	std::string filepath = saves_dir + filename;

	uint32_t width = Grid::get_width();
	uint32_t height = Grid::get_height();
	uint8_t attr_count = Grid::get_attr_count();
	std::vector<Cell> cells = Grid::get_all_cells_full();

	std::thread([filepath, current_set, width, height, attr_count, cells = std::move(cells), quality, callback]() {
		bool ok = write_cells_file(filepath, current_set, cells, width, height, quality, attr_count);

		WorkshopClient::enqueue_main_thread([callback, ok]() {
			Window::decrement_busy();
			if (callback) {
				callback(ok);
			}
		});
	}).detach();
}

bool SaveManager::load_from_file(const std::string& path_or_name, const std::string& current_set,
								 std::string& loaded_set, LoadPlacement placement) {
	std::string filepath = path_or_name;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + path_or_name;
	}
	if (filepath.length() < 5 || filepath.substr(filepath.length() - 5) != ".save") {
		filepath += ".save";
	}

	RawCellsFile raw;
	if (!read_raw_cells_file(filepath, raw)) {
		return false;
	}
	loaded_set = raw.loaded_set;
	uint32_t saved_width = raw.width;
	uint32_t saved_height = raw.height;

	if (loaded_set != current_set) {
		SetManager::set_current_set(loaded_set);
	}

	std::vector<Cell> saved_cells;
	unpack_raw_cells(raw, saved_cells);

	if (placement == LoadPlacement::ResizeGrid &&
		(saved_width != Grid::get_width() || saved_height != Grid::get_height())) {
		Grid::resize(saved_width, saved_height, false);
	}

	Grid::clear();

	if (saved_width == Grid::get_width() && saved_height == Grid::get_height()) {
		Grid::restore_state_full(saved_cells);
	} else if (placement == LoadPlacement::TopLeft) {
		uint32_t copy_w = std::min(saved_width, Grid::get_width());
		uint32_t copy_h = std::min(saved_height, Grid::get_height());
		for (uint32_t y = 0; y < copy_h; ++y) {
			for (uint32_t x = 0; x < copy_w; ++x) {
				Grid::set_cell_full(x, y, saved_cells[y * saved_width + x]);
			}
		}
	} else {
		int offset_x = (static_cast<int>(Grid::get_width()) - static_cast<int>(saved_width)) / 2;
		int offset_y = (static_cast<int>(Grid::get_height()) - static_cast<int>(saved_height)) / 2;
		for (uint32_t sy = 0; sy < saved_height; ++sy) {
			int gy = offset_y + static_cast<int>(sy);
			if (gy < 0 || gy >= static_cast<int>(Grid::get_height()))
				continue;
			for (uint32_t sx = 0; sx < saved_width; ++sx) {
				int gx = offset_x + static_cast<int>(sx);
				if (gx < 0 || gx >= static_cast<int>(Grid::get_width()))
					continue;
				Grid::set_cell_full(static_cast<uint32_t>(gx), static_cast<uint32_t>(gy),
									saved_cells[sy * saved_width + sx]);
			}
		}
	}

	if (Grid::get_processing_mode() == ProcessingMode::GPU) {
		Grid::sync_to_gpu();
	}
	UndoManager::init();
	return true;
}

void SaveManager::load_from_file_async(
	const std::string& path_or_name, const std::string& current_set, LoadPlacement placement,
	const std::function<void(bool success, const std::string& loaded_set)>& callback) {
	Window::increment_busy();

	std::string filepath = path_or_name;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + path_or_name;
	}
	if (filepath.length() < 5 || filepath.substr(filepath.length() - 5) != ".save") {
		filepath += ".save";
	}

	std::thread([filepath, current_set, placement, callback]() {
		RawCellsFile raw;
		bool read_ok = read_raw_cells_file(filepath, raw);

		WorkshopClient::enqueue_main_thread([callback, read_ok, current_set, placement, raw = std::move(raw)]() {
			Window::decrement_busy();
			if (!read_ok) {
				if (callback) {
					callback(false, "");
				}
				return;
			}

			const std::string& loaded_set = raw.loaded_set;
			uint32_t saved_width = raw.width;
			uint32_t saved_height = raw.height;

			if (loaded_set != current_set) {
				SetManager::set_current_set(loaded_set);
			}

			std::vector<Cell> saved_cells;
			unpack_raw_cells(raw, saved_cells);

			if (placement == LoadPlacement::ResizeGrid &&
				(saved_width != Grid::get_width() || saved_height != Grid::get_height())) {
				Grid::resize(saved_width, saved_height, false);
			}

			Grid::clear();

			if (saved_width == Grid::get_width() && saved_height == Grid::get_height()) {
				Grid::restore_state_full(saved_cells);
			} else if (placement == LoadPlacement::TopLeft) {
				uint32_t copy_w = std::min(saved_width, Grid::get_width());
				uint32_t copy_h = std::min(saved_height, Grid::get_height());
				for (uint32_t y = 0; y < copy_h; ++y) {
					for (uint32_t x = 0; x < copy_w; ++x) {
						Grid::set_cell_full(x, y, saved_cells[y * saved_width + x]);
					}
				}
			} else {
				int offset_x = (static_cast<int>(Grid::get_width()) - static_cast<int>(saved_width)) / 2;
				int offset_y = (static_cast<int>(Grid::get_height()) - static_cast<int>(saved_height)) / 2;
				for (uint32_t sy = 0; sy < saved_height; ++sy) {
					int gy = offset_y + static_cast<int>(sy);
					if (gy < 0 || gy >= static_cast<int>(Grid::get_height()))
						continue;
					for (uint32_t sx = 0; sx < saved_width; ++sx) {
						int gx = offset_x + static_cast<int>(sx);
						if (gx < 0 || gx >= static_cast<int>(Grid::get_width()))
							continue;
						Grid::set_cell_full(static_cast<uint32_t>(gx), static_cast<uint32_t>(gy),
											saved_cells[sy * saved_width + sx]);
					}
				}
			}

			if (Grid::get_processing_mode() == ProcessingMode::GPU) {
				Grid::sync_to_gpu();
			}
			UndoManager::init();

			if (callback) {
				callback(true, loaded_set);
			}
		});
	}).detach();
}

bool SaveManager::inspect_save_file(const std::string& path_or_name, const std::string& current_set,
									SaveFileInfo& info) {
	std::string filepath = path_or_name;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + path_or_name;
	}
	if (filepath.length() < 5 || filepath.substr(filepath.length() - 5) != ".save") {
		filepath += ".save";
	}

	std::ifstream file(filepath, std::ios::binary);
	if (!file.is_open())
		return false;

	std::string set_line;
	if (!std::getline(file, set_line))
		return false;
	while (!set_line.empty() && (set_line.back() == '\r' || set_line.back() == '\n' || set_line.back() == ' ')) {
		set_line.pop_back();
	}

	uint32_t magic = 0;
	file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
	if (!file || magic != SAVE_MAGIC)
		return false;

	uint16_t version = 0;
	uint8_t quality_u8 = 0, flags = 0;
	uint32_t width = 0, height = 0;
	file.read(reinterpret_cast<char*>(&version), sizeof(version));
	file.read(reinterpret_cast<char*>(&quality_u8), sizeof(quality_u8));
	file.read(reinterpret_cast<char*>(&flags), sizeof(flags));
	file.read(reinterpret_cast<char*>(&width), sizeof(width));
	file.read(reinterpret_cast<char*>(&height), sizeof(height));
	if (!file)
		return false;

	info.filename = std::filesystem::path(filepath).filename().string();
	info.name = std::filesystem::path(filepath).stem().string();
	info.set_name = set_line;
	info.width = width;
	info.height = height;
	info.dimensions_differ = (width != Grid::get_width() || height != Grid::get_height());
	info.is_online = false;
	info.workshop_id = "";
	info.author = "";
	info.version = 1;
	try {
		info.file_size = std::filesystem::file_size(filepath);
	} catch (...) {
		info.file_size = 0;
	}

	std::string meta_path = filepath + ".ini";
	if (std::filesystem::exists(meta_path)) {
		std::ifstream mf(meta_path);
		std::string mline;
		while (std::getline(mf, mline)) {
			size_t eq = mline.find('=');
			if (eq == std::string::npos)
				continue;
			std::string k = mline.substr(0, eq);
			std::string v = mline.substr(eq + 1);
			while (!k.empty() && (k.back() == ' ' || k.back() == '\t' || k.back() == '\r'))
				k.pop_back();
			while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r'))
				v.pop_back();
			size_t kp = k.find_first_not_of(" \t");
			if (kp != std::string::npos)
				k = k.substr(kp);
			size_t vp = v.find_first_not_of(" \t");
			if (vp != std::string::npos)
				v = v.substr(vp);

			if (k == "workshop_id") {
				info.workshop_id = v;
				if (!v.empty())
					info.is_online = true;
			} else if (k == "workshop_hash") {
				info.workshop_hash = v;
			} else if (k == "file_hash") {
				info.file_hash = v;
			} else if (k == "author") {
				info.author = v;
			} else if (k == "version") {
				try {
					info.version = static_cast<uint32_t>(std::stoul(v));
				} catch (...) {}
			} else if (k == "forked_from_id") {
				info.forked_from_id = v;
			} else if (k == "forked_from_author") {
				info.forked_from_author = v;
			} else if (k == "forked_from_version") {
				try {
					info.forked_from_version = static_cast<uint32_t>(std::stoul(v));
				} catch (...) {}
			}
		}
	}
	return true;
}

void SaveManager::set_save_workshop_info(const std::string& name_or_filename, const std::string& current_set,
										 const std::string& workshop_id, const std::string& workshop_hash,
										 const std::string& author, uint32_t version) {
	std::string filepath = name_or_filename;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + name_or_filename;
	}
	if (filepath.length() < 5 || filepath.substr(filepath.length() - 5) != ".save") {
		filepath += ".save";
	}
	std::string meta_path = filepath + ".ini";
	std::error_code ec;
	std::filesystem::create_directories(std::filesystem::path(meta_path).parent_path(), ec);
	std::ofstream out(meta_path);
	if (out.is_open()) {
		out << "[Workshop]\n";
		out << "workshop_id = " << workshop_id << "\n";
		out << "workshop_hash = " << workshop_hash << "\n";
		out << "author = " << author << "\n";
		out << "version = " << version << "\n";
		std::string f_hash = compute_file_hash(filepath);
		if (!f_hash.empty()) {
			out << "file_hash = " << f_hash << "\n";
		}
	}
}

void SaveManager::clear_save_workshop_info(const std::string& name_or_filename, const std::string& current_set) {
	std::string filepath = name_or_filename;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + name_or_filename;
	}
	if (filepath.length() < 5 || filepath.substr(filepath.length() - 5) != ".save") {
		filepath += ".save";
	}
	std::string meta_path = filepath + ".ini";
	std::error_code ec;
	std::filesystem::remove(meta_path, ec);
	WorkshopCache::remove_transient(filepath);
}

void SaveManager::set_stamp_workshop_info(const std::string& name_or_filename, const std::string& current_set,
										  const std::string& workshop_id, const std::string& workshop_hash,
										  const std::string& author, uint32_t version) {
	std::string filepath = name_or_filename;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + name_or_filename;
	}
	if (filepath.length() < 6 || filepath.substr(filepath.length() - 6) != ".stamp") {
		filepath += ".stamp";
	}
	std::string meta_path = filepath + ".ini";
	std::error_code ec;
	std::filesystem::create_directories(std::filesystem::path(meta_path).parent_path(), ec);
	std::ofstream out(meta_path);
	if (out.is_open()) {
		out << "[Workshop]\n";
		out << "workshop_id = " << workshop_id << "\n";
		out << "workshop_hash = " << workshop_hash << "\n";
		out << "author = " << author << "\n";
		out << "version = " << version << "\n";
		std::string f_hash = compute_file_hash(filepath);
		if (!f_hash.empty()) {
			out << "file_hash = " << f_hash << "\n";
		}
	}
}

void SaveManager::clear_stamp_workshop_info(const std::string& name_or_filename, const std::string& current_set) {
	std::string filepath = name_or_filename;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + name_or_filename;
	}
	if (filepath.length() < 6 || filepath.substr(filepath.length() - 6) != ".stamp") {
		filepath += ".stamp";
	}
	std::string meta_path = filepath + ".ini";
	std::error_code ec;
	std::filesystem::remove(meta_path, ec);
	WorkshopCache::remove_transient(filepath);
}

std::vector<SaveFileInfo> SaveManager::get_save_files(const std::string& current_set) {
	std::vector<SaveFileInfo> list;
	std::string dir = get_saves_directory(current_set);
	if (std::filesystem::exists(dir) && std::filesystem::is_directory(dir)) {
		for (const auto& entry : std::filesystem::directory_iterator(dir)) {
			if (entry.is_regular_file() && entry.path().extension() == ".save") {
				SaveFileInfo info;
				if (inspect_save_file(entry.path().string(), current_set, info)) {
					list.push_back(info);
				}
			}
		}
	}
	std::sort(list.begin(), list.end(),
			  [](const SaveFileInfo& a, const SaveFileInfo& b) { return a.filename < b.filename; });
	return list;
}

bool SaveManager::delete_save_file(const std::string& filename, const std::string& current_set) {
	std::string filepath = get_saves_directory(current_set) + filename;
	try {
		return std::filesystem::remove(filepath);
	} catch (...) {
		return false;
	}
}

bool SaveManager::duplicate_save_file(const std::string& filename, const std::string& new_name,
									  const std::string& current_set) {
	std::string dir = get_saves_directory(current_set);
	std::error_code ec;
	std::filesystem::create_directories(dir, ec);
	std::string old_path = dir + filename;
	std::string new_filename = new_name;
	if (new_filename.length() < 5 || new_filename.substr(new_filename.length() - 5) != ".save") {
		new_filename += ".save";
	}
	std::string new_path = dir + new_filename;
	try {
		return std::filesystem::copy_file(old_path, new_path, std::filesystem::copy_options::overwrite_existing);
	} catch (...) {
		return false;
	}
}

bool SaveManager::migrate_save_file(const std::string& filename, const std::string& source_set,
									const std::string& target_set) {
	std::string src_path = get_saves_directory(source_set) + filename;
	std::ifstream in(src_path, std::ios::binary);
	if (!in.is_open())
		return false;

	std::string old_set_line;
	std::getline(in, old_set_line);

	std::vector<char> remaining_data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	in.close();

	std::string dst_dir = get_saves_directory(target_set);
	std::error_code ec;
	std::filesystem::create_directories(dst_dir, ec);
	std::string dst_path = dst_dir + filename;
	std::ofstream out(dst_path, std::ios::binary);
	if (!out.is_open())
		return false;

	out << target_set << "\n";
	if (!remaining_data.empty()) {
		out.write(remaining_data.data(), static_cast<int>(remaining_data.size()));
	}
	out.close();

	SaveFileInfo src_info;
	inspect_save_file(filename, source_set, src_info);

	std::string dst_ini = dst_path + ".ini";
	std::ofstream out_ini(dst_ini);
	if (out_ini.is_open()) {
		out_ini << "[Workshop]\n";
		out_ini << "workshop_id = \n";
		out_ini << "workshop_hash = \n";
		out_ini << "author = " << src_info.author << "\n";
		out_ini << "version = 1\n";
		if (!src_info.workshop_id.empty()) {
			out_ini << "forked_from_id = " << src_info.workshop_id << "\n";
			out_ini << "forked_from_author = " << src_info.author << "\n";
			out_ini << "forked_from_version = " << src_info.version << "\n";
		} else if (!src_info.forked_from_id.empty()) {
			out_ini << "forked_from_id = " << src_info.forked_from_id << "\n";
			out_ini << "forked_from_author = " << src_info.forked_from_author << "\n";
			out_ini << "forked_from_version = " << src_info.forked_from_version << "\n";
		}
	}
	return true;
}

bool SaveManager::fork_save_to_set(const std::string& src_filepath, const std::string& target_set,
								   const std::string& new_name, const std::string& forked_from_id,
								   const std::string& forked_from_author, uint32_t forked_from_version) {
	std::ifstream in(src_filepath, std::ios::binary);
	if (!in.is_open())
		return false;

	std::string old_set_line;
	std::getline(in, old_set_line);

	std::vector<char> remaining_data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	in.close();

	std::string dst_dir = get_saves_directory(target_set);
	std::error_code ec;
	std::filesystem::create_directories(dst_dir, ec);
	std::string dst_name = new_name;
	if (dst_name.length() < 5 || dst_name.substr(dst_name.length() - 5) != ".save") {
		dst_name += ".save";
	}
	std::string dst_path = dst_dir + dst_name;
	std::ofstream out(dst_path, std::ios::binary);
	if (!out.is_open())
		return false;

	out << target_set << "\n";
	if (!remaining_data.empty()) {
		out.write(remaining_data.data(), static_cast<int>(remaining_data.size()));
	}
	out.close();

	std::string dst_ini = dst_path + ".ini";
	std::ofstream out_ini(dst_ini);
	if (out_ini.is_open()) {
		out_ini << "[Workshop]\n";
		out_ini << "workshop_id = \n";
		out_ini << "workshop_hash = \n";
		out_ini << "author = " << (forked_from_author.empty() ? "Player" : forked_from_author) << "\n";
		out_ini << "version = 1\n";
		if (!forked_from_id.empty()) {
			out_ini << "forked_from_id = " << forked_from_id << "\n";
			out_ini << "forked_from_author = " << forked_from_author << "\n";
			out_ini << "forked_from_version = " << forked_from_version << "\n";
		}
	}
	return true;
}

bool SaveManager::save_stamp_to_file(const std::string& name, const std::string& current_set,
									 const std::vector<Cell>& cells, uint32_t width, uint32_t height,
									 CompressionQuality quality) {
	if (cells.empty() || width == 0 || height == 0 || cells.size() != static_cast<size_t>(width) * height) {
		return false;
	}
	std::string saves_dir = get_saves_directory(current_set);
	std::error_code ec;
	std::filesystem::create_directories(saves_dir, ec);
	std::string filename = name;
	if (filename.length() < 6 || filename.substr(filename.length() - 6) != ".stamp") {
		filename += ".stamp";
	}
	std::string filepath = saves_dir + filename;
	return write_cells_file(filepath, current_set, cells, width, height, quality);
}

void SaveManager::save_stamp_to_file_async(const std::string& name, const std::string& current_set,
										   const std::vector<Cell>& cells, uint32_t width, uint32_t height,
										   CompressionQuality quality,
										   const std::function<void(bool success)>& callback) {
	if (cells.empty() || width == 0 || height == 0 || cells.size() != static_cast<size_t>(width) * height) {
		if (callback) {
			callback(false);
		}
		return;
	}
	Window::increment_busy();

	std::string saves_dir = get_saves_directory(current_set);
	std::error_code ec;
	std::filesystem::create_directories(saves_dir, ec);
	std::string filename = name;
	if (filename.length() < 6 || filename.substr(filename.length() - 6) != ".stamp") {
		filename += ".stamp";
	}
	std::string filepath = saves_dir + filename;
	uint8_t attr_count = Grid::get_attr_count();

	std::thread([filepath, current_set, width, height, attr_count, cells, quality, callback]() {
		bool ok = write_cells_file(filepath, current_set, cells, width, height, quality, attr_count);

		WorkshopClient::enqueue_main_thread([callback, ok]() {
			Window::decrement_busy();
			if (callback) {
				callback(ok);
			}
		});
	}).detach();
}

bool SaveManager::load_stamp_from_file(const std::string& path_or_name, const std::string& current_set,
									   std::vector<Cell>& out_cells, uint32_t& out_width, uint32_t& out_height) {
	std::string filepath = path_or_name;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + path_or_name;
	}
	if (filepath.length() < 6 || filepath.substr(filepath.length() - 6) != ".stamp") {
		filepath += ".stamp";
	}

	std::string loaded_set;
	return read_cells_file(filepath, loaded_set, out_cells, out_width, out_height);
}

void SaveManager::load_stamp_from_file_async(const std::string& path_or_name, const std::string& current_set,
											 const std::function<void(bool success, const std::vector<Cell>& cells,
																	  uint32_t width, uint32_t height)>& callback) {
	Window::increment_busy();

	std::string filepath = path_or_name;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + path_or_name;
	}
	if (filepath.length() < 6 || filepath.substr(filepath.length() - 6) != ".stamp") {
		filepath += ".stamp";
	}

	std::thread([filepath, callback]() {
		RawCellsFile raw;
		bool ok = read_raw_cells_file(filepath, raw);

		WorkshopClient::enqueue_main_thread([callback, ok, raw = std::move(raw)]() {
			Window::decrement_busy();
			if (callback) {
				std::vector<Cell> cells;
				if (ok) {
					unpack_raw_cells(raw, cells);
				}
				callback(ok, cells, raw.width, raw.height);
			}
		});
	}).detach();
}

bool SaveManager::inspect_stamp_file(const std::string& path_or_name, const std::string& current_set,
									 StampFileInfo& info) {
	std::string filepath = path_or_name;
	if (filepath.find('/') == std::string::npos && filepath.find('\\') == std::string::npos) {
		filepath = get_saves_directory(current_set) + path_or_name;
	}
	if (filepath.length() < 6 || filepath.substr(filepath.length() - 6) != ".stamp") {
		filepath += ".stamp";
	}

	std::ifstream file(filepath, std::ios::binary);
	if (!file.is_open())
		return false;

	std::string set_line;
	if (!std::getline(file, set_line))
		return false;
	while (!set_line.empty() && (set_line.back() == '\r' || set_line.back() == '\n' || set_line.back() == ' ')) {
		set_line.pop_back();
	}

	uint32_t magic = 0;
	file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
	if (!file || magic != SAVE_MAGIC)
		return false;

	uint16_t version = 0;
	uint8_t quality_u8 = 0, flags = 0;
	uint32_t width = 0, height = 0;
	file.read(reinterpret_cast<char*>(&version), sizeof(version));
	file.read(reinterpret_cast<char*>(&quality_u8), sizeof(quality_u8));
	file.read(reinterpret_cast<char*>(&flags), sizeof(flags));
	file.read(reinterpret_cast<char*>(&width), sizeof(width));
	file.read(reinterpret_cast<char*>(&height), sizeof(height));
	if (!file)
		return false;

	info.filename = std::filesystem::path(filepath).filename().string();
	info.name = std::filesystem::path(filepath).stem().string();
	info.set_name = set_line;
	info.width = width;
	info.height = height;
	info.is_online = false;
	info.workshop_id = "";
	info.author = "";
	info.version = 1;
	try {
		info.file_size = std::filesystem::file_size(filepath);
	} catch (...) {
		info.file_size = 0;
	}

	std::string meta_path = filepath + ".ini";
	if (std::filesystem::exists(meta_path)) {
		std::ifstream mf(meta_path);
		std::string mline;
		while (std::getline(mf, mline)) {
			size_t eq = mline.find('=');
			if (eq == std::string::npos)
				continue;
			std::string k = mline.substr(0, eq);
			std::string v = mline.substr(eq + 1);
			while (!k.empty() && (k.back() == ' ' || k.back() == '\t' || k.back() == '\r'))
				k.pop_back();
			while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r'))
				v.pop_back();
			size_t kp = k.find_first_not_of(" \t");
			if (kp != std::string::npos)
				k = k.substr(kp);
			size_t vp = v.find_first_not_of(" \t");
			if (vp != std::string::npos)
				v = v.substr(vp);

			if (k == "workshop_id") {
				info.workshop_id = v;
				if (!v.empty())
					info.is_online = true;
			} else if (k == "workshop_hash") {
				info.workshop_hash = v;
			} else if (k == "file_hash") {
				info.file_hash = v;
			} else if (k == "author") {
				info.author = v;
			} else if (k == "version") {
				try {
					info.version = static_cast<uint32_t>(std::stoul(v));
				} catch (...) {}
			} else if (k == "forked_from_id") {
				info.forked_from_id = v;
			} else if (k == "forked_from_author") {
				info.forked_from_author = v;
			} else if (k == "forked_from_version") {
				try {
					info.forked_from_version = static_cast<uint32_t>(std::stoul(v));
				} catch (...) {}
			}
		}
	}
	return true;
}

std::vector<StampFileInfo> SaveManager::get_stamp_files(const std::string& current_set) {
	std::vector<StampFileInfo> list;
	std::string dir = get_saves_directory(current_set);
	if (std::filesystem::exists(dir) && std::filesystem::is_directory(dir)) {
		for (const auto& entry : std::filesystem::directory_iterator(dir)) {
			if (entry.is_regular_file() && entry.path().extension() == ".stamp") {
				StampFileInfo info;
				if (inspect_stamp_file(entry.path().string(), current_set, info)) {
					list.push_back(info);
				}
			}
		}
	}
	std::sort(list.begin(), list.end(),
			  [](const StampFileInfo& a, const StampFileInfo& b) { return a.filename < b.filename; });
	return list;
}

bool SaveManager::delete_stamp_file(const std::string& filename, const std::string& current_set) {
	std::string filepath = get_saves_directory(current_set) + filename;
	try {
		return std::filesystem::remove(filepath);
	} catch (...) {
		return false;
	}
}

bool SaveManager::migrate_stamp_file(const std::string& filename, const std::string& source_set,
									 const std::string& target_set) {
	std::string src_path = get_saves_directory(source_set) + filename;
	std::ifstream in(src_path, std::ios::binary);
	if (!in.is_open())
		return false;

	std::string old_set_line;
	std::getline(in, old_set_line);

	std::vector<char> remaining_data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	in.close();

	std::string dst_dir = get_saves_directory(target_set);
	std::error_code ec;
	std::filesystem::create_directories(dst_dir, ec);
	std::string dst_path = dst_dir + filename;
	std::ofstream out(dst_path, std::ios::binary);
	if (!out.is_open())
		return false;

	out << target_set << "\n";
	if (!remaining_data.empty()) {
		out.write(remaining_data.data(), static_cast<int>(remaining_data.size()));
	}
	out.close();

	StampFileInfo src_info;
	inspect_stamp_file(filename, source_set, src_info);

	std::string dst_ini = dst_path + ".ini";
	std::ofstream out_ini(dst_ini);
	if (out_ini.is_open()) {
		out_ini << "[Workshop]\n";
		out_ini << "workshop_id = \n";
		out_ini << "workshop_hash = \n";
		out_ini << "author = " << src_info.author << "\n";
		out_ini << "version = 1\n";
		if (!src_info.workshop_id.empty()) {
			out_ini << "forked_from_id = " << src_info.workshop_id << "\n";
			out_ini << "forked_from_author = " << src_info.author << "\n";
			out_ini << "forked_from_version = " << src_info.version << "\n";
		} else if (!src_info.forked_from_id.empty()) {
			out_ini << "forked_from_id = " << src_info.forked_from_id << "\n";
			out_ini << "forked_from_author = " << src_info.forked_from_author << "\n";
			out_ini << "forked_from_version = " << src_info.forked_from_version << "\n";
		}
	}
	return true;
}

bool SaveManager::fork_stamp_to_set(const std::string& src_filepath, const std::string& target_set,
									const std::string& new_name, const std::string& forked_from_id,
									const std::string& forked_from_author, uint32_t forked_from_version) {
	std::ifstream in(src_filepath, std::ios::binary);
	if (!in.is_open())
		return false;

	std::string old_set_line;
	std::getline(in, old_set_line);

	std::vector<char> remaining_data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	in.close();

	std::string dst_dir = get_saves_directory(target_set);
	std::error_code ec;
	std::filesystem::create_directories(dst_dir, ec);
	std::string dst_name = new_name;
	if (dst_name.length() < 6 || dst_name.substr(dst_name.length() - 6) != ".stamp") {
		dst_name += ".stamp";
	}
	std::string dst_path = dst_dir + dst_name;
	std::ofstream out(dst_path, std::ios::binary);
	if (!out.is_open())
		return false;

	out << target_set << "\n";
	if (!remaining_data.empty()) {
		out.write(remaining_data.data(), static_cast<int>(remaining_data.size()));
	}
	out.close();

	std::string dst_ini = dst_path + ".ini";
	std::ofstream out_ini(dst_ini);
	if (out_ini.is_open()) {
		out_ini << "[Workshop]\n";
		out_ini << "workshop_id = \n";
		out_ini << "workshop_hash = \n";
		out_ini << "author = " << (forked_from_author.empty() ? "Player" : forked_from_author) << "\n";
		out_ini << "version = 1\n";
		if (!forked_from_id.empty()) {
			out_ini << "forked_from_id = " << forked_from_id << "\n";
			out_ini << "forked_from_author = " << forked_from_author << "\n";
			out_ini << "forked_from_version = " << forked_from_version << "\n";
		}
	}
	return true;
}

void SaveManager::estimate_save_size(uint32_t width, uint32_t height, CompressionQuality quality, size_t& out_orig_size,
									 size_t& out_final_size) {
	std::vector<Cell> cells = Grid::get_all_cells_full();
	estimate_stamp_size(cells, width, height, quality, out_orig_size, out_final_size);
}

void SaveManager::estimate_stamp_size(const std::vector<Cell>& cells, uint32_t width, uint32_t height,
									  CompressionQuality quality, size_t& out_orig_size, size_t& out_final_size) {
	const uint8_t ac = Grid::get_attr_count();
	const size_t total_cells = static_cast<size_t>(width) * height;
	out_orig_size = total_cells * (sizeof(MaterialID) + static_cast<size_t>(ac) * sizeof(float));
	if (cells.empty() || width == 0 || height == 0) {
		out_final_size = 0;
		return;
	}

	size_t N = std::min(cells.size(), total_cells);
	MaterialID max_mat = 0;
	bool has_attr = false;
	for (size_t i = 0; i < N; ++i) {
		MaterialID m = cells[i].material;
		if (m > max_mat) {
			max_mat = m;
		}
		if (!has_attr && ac > 0) {
			for (uint8_t a = 0; a < ac; ++a) {
				if (cells[i].attrs[a] != 0.0f) {
					has_attr = true;
					break;
				}
			}
		}
	}

	const uint8_t mat_pack_bits = compute_mat_pack_bits(max_mat);
	std::vector<uint8_t> mat_buffer;
	pack_materials_buffer(cells, N, mat_pack_bits, mat_buffer);

	int deflate_level = MZ_DEFAULT_LEVEL;
	if (quality == CompressionQuality::Low) {
		deflate_level = MZ_BEST_SPEED;
	} else if (quality == CompressionQuality::High) {
		deflate_level = MZ_BEST_COMPRESSION;
	}

	mz_ulong mat_bound = mz_compressBound(static_cast<mz_ulong>(mat_buffer.size()));
	std::vector<uint8_t> mat_comp(mat_bound);
	mz_ulong mat_comp_len = mat_bound;
	mz_compress2(mat_comp.data(), &mat_comp_len, mat_buffer.data(), static_cast<mz_ulong>(mat_buffer.size()),
				 deflate_level);

	size_t attr_size = 0;
	if (has_attr && ac > 0) {
		std::vector<float> raw_attrs(N * ac);
		for (size_t i = 0; i < N; ++i) {
			float* dst = &raw_attrs[i * ac];
			for (uint8_t a = 0; a < ac; ++a) {
				dst[a] = cells[i].attrs[a];
			}
		}
		const size_t raw_attr_bytes = raw_attrs.size() * sizeof(float);

		if (quality == CompressionQuality::Low) {
			attr_size = raw_attr_bytes;
		} else {
			mz_ulong attr_bound = mz_compressBound(static_cast<mz_ulong>(raw_attr_bytes));
			std::vector<uint8_t> attr_comp(attr_bound);
			mz_ulong attr_comp_len = attr_bound;
			mz_compress2(attr_comp.data(), &attr_comp_len, reinterpret_cast<const uint8_t*>(raw_attrs.data()),
						 static_cast<mz_ulong>(raw_attr_bytes), deflate_level);
			attr_size = attr_comp_len;
		}
	}

	size_t header_size = 36;
	out_final_size = header_size + mat_comp_len + attr_size;
}

bool SaveManager::is_file_highest_compression(const std::string& filepath) {
	std::ifstream file(filepath, std::ios::binary);
	if (!file.is_open())
		return false;

	std::string set_line;
	if (!std::getline(file, set_line))
		return false;

	uint32_t magic = 0;
	file.read(reinterpret_cast<char*>(&magic), sizeof(magic));
	if (!file || magic != SAVE_MAGIC)
		return false;

	uint16_t version = 0;
	uint8_t quality_u8 = 0;
	file.read(reinterpret_cast<char*>(&version), sizeof(version));
	file.read(reinterpret_cast<char*>(&quality_u8), sizeof(quality_u8));
	return (file.good() && quality_u8 == static_cast<uint8_t>(CompressionQuality::High));
}

bool SaveManager::is_buffer_highest_compression(const std::vector<uint8_t>& bytes) {
	if (bytes.size() < 12)
		return false;
	size_t pos = 0;
	while (pos < bytes.size() && bytes[pos] != '\n') {
		pos++;
	}
	if (pos >= bytes.size())
		return false;
	pos++;
	if (pos + 7 > bytes.size())
		return false;
	uint32_t magic = 0;
	std::memcpy(&magic, bytes.data() + pos, sizeof(magic));
	if (magic != SAVE_MAGIC)
		return false;
	uint8_t quality_u8 = bytes[pos + 6];
	return (quality_u8 == static_cast<uint8_t>(CompressionQuality::High));
}

bool SaveManager::recompress_to_highest(std::vector<uint8_t>& in_out_bytes, const std::string& current_set) {
	if (is_buffer_highest_compression(in_out_bytes)) {
		return false;
	}
	std::string saves_dir = get_saves_directory(current_set);
	std::string tmp_in = saves_dir + "__recomp_in.tmp";
	std::string tmp_out = saves_dir + "__recomp_out.tmp";

	{
		std::ofstream fout(tmp_in, std::ios::binary);
		if (!fout.is_open())
			return false;
		fout.write(reinterpret_cast<const char*>(in_out_bytes.data()), static_cast<int>(in_out_bytes.size()));
	}

	std::string loaded_set;
	std::vector<Cell> cells;
	uint32_t width = 0, height = 0;
	bool read_ok = read_cells_file(tmp_in, loaded_set, cells, width, height);
	std::error_code ec;
	std::filesystem::remove(tmp_in, ec);

	if (!read_ok || cells.empty() || width == 0 || height == 0) {
		return false;
	}

	if (loaded_set.empty()) {
		loaded_set = current_set;
	}

	bool write_ok = write_cells_file(tmp_out, loaded_set, cells, width, height, CompressionQuality::High);
	if (!write_ok) {
		std::filesystem::remove(tmp_out, ec);
		return false;
	}

	std::ifstream fin(tmp_out, std::ios::binary);
	if (!fin.is_open()) {
		std::filesystem::remove(tmp_out, ec);
		return false;
	}
	in_out_bytes.assign((std::istreambuf_iterator<char>(fin)), std::istreambuf_iterator<char>());
	fin.close();
	std::filesystem::remove(tmp_out, ec);
	return true;
}
