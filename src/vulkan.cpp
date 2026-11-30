#include "vulkan.hpp"

#include <fmt/base.h>

#include <algorithm>
#include <bit>
#include <cstring>

#include "grid.hpp"
#include "material_manager.hpp"
#include "resources/simulation_spv.h"
#include "set_manager.hpp"

bool Vulkan::initialized = false;
bool Vulkan::is_integrated = false;
bool Vulkan::prevent_downclocking = false;
int Vulkan::heatmap_attr_index = -1;
uint32_t Vulkan::width = 0;
uint32_t Vulkan::height = 0;
uint32_t Vulkan::allocated_stride_u32 = 1;
int Vulkan::last_sampled_hover_x = -1;
int Vulkan::last_sampled_hover_y = -1;
bool Vulkan::active_reach_valid = false;

VkInstance Vulkan::instance = VK_NULL_HANDLE;
VkPhysicalDevice Vulkan::physical_device = VK_NULL_HANDLE;
VkDevice Vulkan::device = VK_NULL_HANDLE;
VkQueue Vulkan::compute_queue = VK_NULL_HANDLE;
uint32_t Vulkan::compute_queue_family = 0;

VkCommandPool Vulkan::command_pool = VK_NULL_HANDLE;
VkCommandBuffer Vulkan::command_buffer = VK_NULL_HANDLE;
VkFence Vulkan::fence = VK_NULL_HANDLE;

VkShaderModule Vulkan::compute_shader_module = VK_NULL_HANDLE;
VkDescriptorSetLayout Vulkan::descriptor_set_layout = VK_NULL_HANDLE;
VkPipelineLayout Vulkan::pipeline_layout = VK_NULL_HANDLE;
VkPipeline Vulkan::compute_pipeline = VK_NULL_HANDLE;
VkDescriptorPool Vulkan::descriptor_pool = VK_NULL_HANDLE;
VkDescriptorSet Vulkan::descriptor_set = VK_NULL_HANDLE;

VkBuffer Vulkan::current_grid_buffer = VK_NULL_HANDLE;
VkDeviceMemory Vulkan::current_grid_memory = VK_NULL_HANDLE;

VkBuffer Vulkan::next_grid_buffer = VK_NULL_HANDLE;
VkDeviceMemory Vulkan::next_grid_memory = VK_NULL_HANDLE;

VkBuffer Vulkan::rules_buffer = VK_NULL_HANDLE;
VkDeviceMemory Vulkan::rules_memory = VK_NULL_HANDLE;
GpuRulesHeader* Vulkan::rules_mapped = nullptr;

VkBuffer Vulkan::display_buffer = VK_NULL_HANDLE;
VkDeviceMemory Vulkan::display_memory = VK_NULL_HANDLE;
uint32_t* Vulkan::display_mapped = nullptr;

VkBuffer Vulkan::stats_buffer = VK_NULL_HANDLE;
VkDeviceMemory Vulkan::stats_memory = VK_NULL_HANDLE;
uint32_t* Vulkan::stats_mapped = nullptr;

VkBuffer Vulkan::staging_buffer = VK_NULL_HANDLE;
VkDeviceMemory Vulkan::staging_memory = VK_NULL_HANDLE;
void* Vulkan::staging_mapped = nullptr;

static constexpr VkDeviceSize STATS_BUFFER_BYTES = sizeof(uint32_t) * 16;

VkDeviceSize Vulkan::get_active_grid_bytes() {
	return static_cast<VkDeviceSize>(width) * height *
		   (static_cast<VkDeviceSize>(allocated_stride_u32) * sizeof(uint32_t));
}

void Vulkan::fill_push_constants(GpuPushConstants& pc) {
	pc.sim_width = width;
	pc.sim_height = height;
	pc.heatmap_attr = heatmap_attr_index;
	pc.heatmap_flags = (Grid::get_heatmap_logarithmic() ? 1u : 0u) | (Grid::get_heatmap_custom_range() ? 2u : 0u);
	pc.heatmap_view_min = Grid::get_heatmap_view_min();
	pc.heatmap_view_max = Grid::get_heatmap_view_max();
	pc.cell_stride_u32 = Grid::get_gpu_stride_u32();
	pc.attr_count = Grid::get_attr_count();
	pc.attr_types = Grid::get_attr_types();
	pc.hovered_x = Grid::get_hovered_cell_x();
	pc.hovered_y = Grid::get_hovered_cell_y();
	pc.sim_flags = 0;
	last_sampled_hover_x = pc.hovered_x;
	last_sampled_hover_y = pc.hovered_y;
}

uint32_t Vulkan::find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags preferred,
								  VkMemoryPropertyFlags required) {
	VkPhysicalDeviceMemoryProperties mem_properties;
	vkGetPhysicalDeviceMemoryProperties(physical_device, &mem_properties);

	VkMemoryPropertyFlags combined = preferred | required;
	for (uint32_t i = 0; i < mem_properties.memoryTypeCount; ++i) {
		if ((type_filter & (1u << i)) && (mem_properties.memoryTypes[i].propertyFlags & combined) == combined) {
			return i;
		}
	}

	for (uint32_t i = 0; i < mem_properties.memoryTypeCount; ++i) {
		if ((type_filter & (1u << i)) && (mem_properties.memoryTypes[i].propertyFlags & required) == required) {
			return i;
		}
	}
	return 0xFFFFFFFF;
}

bool Vulkan::create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags preferred_properties,
						   VkMemoryPropertyFlags required_properties, VkBuffer& buffer, VkDeviceMemory& buffer_memory) {
	VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	buffer_info.size = size;
	buffer_info.usage = usage;
	buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	if (vkCreateBuffer(device, &buffer_info, nullptr, &buffer) != VK_SUCCESS) {
		return false;
	}

	VkMemoryRequirements mem_reqs;
	vkGetBufferMemoryRequirements(device, buffer, &mem_reqs);

	uint32_t mem_type_idx = find_memory_type(mem_reqs.memoryTypeBits, preferred_properties, required_properties);
	if (mem_type_idx == 0xFFFFFFFF) {
		mem_type_idx =
			find_memory_type(mem_reqs.memoryTypeBits, 0, required_properties & ~VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (mem_type_idx == 0xFFFFFFFF) {
			return false;
		}
	}

	VkMemoryAllocateInfo alloc_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc_info.allocationSize = mem_reqs.size;
	alloc_info.memoryTypeIndex = mem_type_idx;

	if (vkAllocateMemory(device, &alloc_info, nullptr, &buffer_memory) != VK_SUCCESS) {
		return false;
	}

	if (vkBindBufferMemory(device, buffer, buffer_memory, 0) != VK_SUCCESS) {
		return false;
	}

	return true;
}

bool Vulkan::init(uint32_t sim_width, uint32_t sim_height) {
	if (initialized) {
		return true;
	}

	width = sim_width;
	height = sim_height;
	allocated_stride_u32 = Grid::get_gpu_stride_u32();

	if (volkInitialize() != VK_SUCCESS) {
		fmt::print("Vulkan: volkInitialize failed. Vulkan is not available.\n");
		return false;
	}

	VkApplicationInfo app_info{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app_info.pApplicationName = "Sand3";
	app_info.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
	app_info.pEngineName = "Sand3Engine";
	app_info.engineVersion = VK_MAKE_VERSION(1, 0, 0);
	app_info.apiVersion = VK_API_VERSION_1_1;

	VkInstanceCreateInfo instance_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	instance_info.pApplicationInfo = &app_info;

	if (vkCreateInstance(&instance_info, nullptr, &instance) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to create Vulkan instance.\n");
		return false;
	}

	volkLoadInstance(instance);

	uint32_t device_count = 0;
	vkEnumeratePhysicalDevices(instance, &device_count, nullptr);
	if (device_count == 0) {
		fmt::print("Vulkan: No Vulkan physical devices found.\n");
		shutdown();
		return false;
	}

	std::vector<VkPhysicalDevice> devices(device_count);
	vkEnumeratePhysicalDevices(instance, &device_count, devices.data());

	int best_score = -1;
	for (const auto& dev : devices) {
		VkPhysicalDeviceProperties props;
		vkGetPhysicalDeviceProperties(dev, &props);

		uint32_t queue_family_count = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(dev, &queue_family_count, nullptr);
		std::vector<VkQueueFamilyProperties> queue_families(queue_family_count);
		vkGetPhysicalDeviceQueueFamilyProperties(dev, &queue_family_count, queue_families.data());

		int queue_idx = -1;
		for (uint32_t i = 0; i < queue_family_count; ++i) {
			if (queue_families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
				queue_idx = static_cast<int>(i);
				break;
			}
		}

		if (queue_idx == -1)
			continue;

		int score = 0;
		if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
			score += 1000;
		if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
			score += 100;

		if (score > best_score) {
			best_score = score;
			physical_device = dev;
			compute_queue_family = static_cast<uint32_t>(queue_idx);
		}
	}

	if (physical_device == VK_NULL_HANDLE) {
		fmt::print("Vulkan: No physical device with compute support found.\n");
		shutdown();
		return false;
	}

	VkPhysicalDeviceProperties selected_props;
	vkGetPhysicalDeviceProperties(physical_device, &selected_props);
	is_integrated = (selected_props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
	fmt::print("Vulkan: Selected GPU: {} (Type: {})\n", selected_props.deviceName,
			   is_integrated ? "Integrated" : "Discrete/Other");

	float queue_priority = 1.0f;
	VkDeviceQueueCreateInfo queue_create_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	queue_create_info.queueFamilyIndex = compute_queue_family;
	queue_create_info.queueCount = 1;
	queue_create_info.pQueuePriorities = &queue_priority;

	VkDeviceCreateInfo device_create_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	device_create_info.queueCreateInfoCount = 1;
	device_create_info.pQueueCreateInfos = &queue_create_info;

	if (vkCreateDevice(physical_device, &device_create_info, nullptr, &device) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to create logical device.\n");
		shutdown();
		return false;
	}

	volkLoadDevice(device);
	vkGetDeviceQueue(device, compute_queue_family, 0, &compute_queue);

	VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	pool_info.queueFamilyIndex = compute_queue_family;

	if (vkCreateCommandPool(device, &pool_info, nullptr, &command_pool) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to create command pool.\n");
		shutdown();
		return false;
	}

	VkCommandBufferAllocateInfo alloc_cmd_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	alloc_cmd_info.commandPool = command_pool;
	alloc_cmd_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	alloc_cmd_info.commandBufferCount = 1;

	if (vkAllocateCommandBuffers(device, &alloc_cmd_info, &command_buffer) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to allocate command buffer.\n");
		shutdown();
		return false;
	}

	VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
	if (vkCreateFence(device, &fence_info, nullptr, &fence) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to create fence.\n");
		shutdown();
		return false;
	}

	VkShaderModuleCreateInfo shader_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	shader_info.codeSize = simulation_spv_len;
	shader_info.pCode = reinterpret_cast<const uint32_t*>(simulation_spv);

	if (vkCreateShaderModule(device, &shader_info, nullptr, &compute_shader_module) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to create compute shader module.\n");
		shutdown();
		return false;
	}

	std::array<VkDescriptorSetLayoutBinding, 5> bindings{};
	for (uint32_t i = 0; i < 5; ++i) {
		bindings[i].binding = i;
		bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		bindings[i].descriptorCount = 1;
		bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	}

	VkDescriptorSetLayoutCreateInfo desc_layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	desc_layout_info.bindingCount = static_cast<uint32_t>(bindings.size());
	desc_layout_info.pBindings = bindings.data();

	if (vkCreateDescriptorSetLayout(device, &desc_layout_info, nullptr, &descriptor_set_layout) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to create descriptor set layout.\n");
		shutdown();
		return false;
	}

	VkPushConstantRange push_constant_range{};
	push_constant_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	push_constant_range.offset = 0;
	push_constant_range.size = sizeof(GpuPushConstants);

	VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	pipeline_layout_info.setLayoutCount = 1;
	pipeline_layout_info.pSetLayouts = &descriptor_set_layout;
	pipeline_layout_info.pushConstantRangeCount = 1;
	pipeline_layout_info.pPushConstantRanges = &push_constant_range;

	if (vkCreatePipelineLayout(device, &pipeline_layout_info, nullptr, &pipeline_layout) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to create pipeline layout.\n");
		shutdown();
		return false;
	}

	VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
	pipeline_info.layout = pipeline_layout;
	pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	pipeline_info.stage.module = compute_shader_module;
	pipeline_info.stage.pName = "main";

	if (vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &compute_pipeline) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to create compute pipeline.\n");
		shutdown();
		return false;
	}

	VkDescriptorPoolSize pool_size{};
	pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	pool_size.descriptorCount = 5;

	VkDescriptorPoolCreateInfo desc_pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	desc_pool_info.maxSets = 1;
	desc_pool_info.poolSizeCount = 1;
	desc_pool_info.pPoolSizes = &pool_size;

	if (vkCreateDescriptorPool(device, &desc_pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to create descriptor pool.\n");
		shutdown();
		return false;
	}

	VkDescriptorSetAllocateInfo desc_alloc_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	desc_alloc_info.descriptorPool = descriptor_pool;
	desc_alloc_info.descriptorSetCount = 1;
	desc_alloc_info.pSetLayouts = &descriptor_set_layout;

	if (vkAllocateDescriptorSets(device, &desc_alloc_info, &descriptor_set) != VK_SUCCESS) {
		fmt::print("Vulkan: Failed to allocate descriptor set.\n");
		shutdown();
		return false;
	}

	VkDeviceSize grid_size_bytes = get_active_grid_bytes();
	VkDeviceSize display_size_bytes = static_cast<VkDeviceSize>(width) * height * sizeof(uint32_t);

	create_buffer(grid_size_bytes,
				  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
					  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, current_grid_buffer,
				  current_grid_memory);

	create_buffer(
		grid_size_bytes,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, next_grid_buffer, next_grid_memory);

	create_buffer(sizeof(GpuRulesHeader), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
				  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, rules_buffer,
				  rules_memory);
	vkMapMemory(device, rules_memory, 0, sizeof(GpuRulesHeader), 0, reinterpret_cast<void**>(&rules_mapped));
	std::memset(rules_mapped, 0, sizeof(GpuRulesHeader));

	create_buffer(
		display_size_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, display_buffer, display_memory);
	vkMapMemory(device, display_memory, 0, display_size_bytes, 0, reinterpret_cast<void**>(&display_mapped));
	std::memset(display_mapped, 0, display_size_bytes);

	create_buffer(STATS_BUFFER_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, stats_buffer,
				  stats_memory);
	vkMapMemory(device, stats_memory, 0, STATS_BUFFER_BYTES, 0, reinterpret_cast<void**>(&stats_mapped));
	std::memset(stats_mapped, 0, STATS_BUFFER_BYTES);

	create_buffer(
		grid_size_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging_buffer, staging_memory);
	vkMapMemory(device, staging_memory, 0, grid_size_bytes, 0, &staging_mapped);
	std::memset(staging_mapped, 0, grid_size_bytes);

	std::array<VkDescriptorBufferInfo, 5> buffer_infos{};
	buffer_infos[0] = {current_grid_buffer, 0, grid_size_bytes};
	buffer_infos[1] = {next_grid_buffer, 0, grid_size_bytes};
	buffer_infos[2] = {rules_buffer, 0, sizeof(GpuRulesHeader)};
	buffer_infos[3] = {display_buffer, 0, display_size_bytes};
	buffer_infos[4] = {stats_buffer, 0, STATS_BUFFER_BYTES};

	std::array<VkWriteDescriptorSet, 5> writes{};
	for (uint32_t i = 0; i < 5; ++i) {
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstSet = descriptor_set;
		writes[i].dstBinding = i;
		writes[i].dstArrayElement = 0;
		writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[i].descriptorCount = 1;
		writes[i].pBufferInfo = &buffer_infos[i];
	}

	vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);

	initialized = true;
	update_rules();

	return true;
}

bool Vulkan::resize(uint32_t new_width, uint32_t new_height) {
	if (!initialized || !device) {
		return false;
	}

	vkDeviceWaitIdle(device);

	width = new_width;
	height = new_height;
	allocated_stride_u32 = Grid::get_gpu_stride_u32();

	if (staging_memory) {
		vkUnmapMemory(device, staging_memory);
		vkFreeMemory(device, staging_memory, nullptr);
		vkDestroyBuffer(device, staging_buffer, nullptr);
		staging_memory = VK_NULL_HANDLE;
		staging_buffer = VK_NULL_HANDLE;
		staging_mapped = nullptr;
	}
	if (display_memory) {
		vkUnmapMemory(device, display_memory);
		vkFreeMemory(device, display_memory, nullptr);
		vkDestroyBuffer(device, display_buffer, nullptr);
		display_memory = VK_NULL_HANDLE;
		display_buffer = VK_NULL_HANDLE;
		display_mapped = nullptr;
	}
	if (next_grid_memory) {
		vkFreeMemory(device, next_grid_memory, nullptr);
		vkDestroyBuffer(device, next_grid_buffer, nullptr);
		next_grid_memory = VK_NULL_HANDLE;
		next_grid_buffer = VK_NULL_HANDLE;
	}
	if (current_grid_memory) {
		vkFreeMemory(device, current_grid_memory, nullptr);
		vkDestroyBuffer(device, current_grid_buffer, nullptr);
		current_grid_memory = VK_NULL_HANDLE;
		current_grid_buffer = VK_NULL_HANDLE;
	}

	VkDeviceSize grid_size_bytes = get_active_grid_bytes();
	VkDeviceSize display_size_bytes = static_cast<VkDeviceSize>(width) * height * sizeof(uint32_t);

	create_buffer(grid_size_bytes,
				  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
					  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, current_grid_buffer,
				  current_grid_memory);

	create_buffer(
		grid_size_bytes,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, next_grid_buffer, next_grid_memory);

	create_buffer(
		display_size_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, display_buffer, display_memory);
	vkMapMemory(device, display_memory, 0, display_size_bytes, 0, reinterpret_cast<void**>(&display_mapped));
	std::memset(display_mapped, 0, display_size_bytes);

	create_buffer(
		grid_size_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging_buffer, staging_memory);
	vkMapMemory(device, staging_memory, 0, grid_size_bytes, 0, &staging_mapped);
	std::memset(staging_mapped, 0, grid_size_bytes);

	std::array<VkDescriptorBufferInfo, 5> buffer_infos{};
	buffer_infos[0] = {current_grid_buffer, 0, grid_size_bytes};
	buffer_infos[1] = {next_grid_buffer, 0, grid_size_bytes};
	buffer_infos[2] = {rules_buffer, 0, sizeof(GpuRulesHeader)};
	buffer_infos[3] = {display_buffer, 0, display_size_bytes};
	buffer_infos[4] = {stats_buffer, 0, STATS_BUFFER_BYTES};

	std::array<VkWriteDescriptorSet, 5> writes{};
	for (uint32_t i = 0; i < 5; ++i) {
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstSet = descriptor_set;
		writes[i].dstBinding = i;
		writes[i].dstArrayElement = 0;
		writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[i].descriptorCount = 1;
		writes[i].pBufferInfo = &buffer_infos[i];
	}

	vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
	return true;
}

void Vulkan::ensure_grid_buffers() {
	if (initialized && allocated_stride_u32 != Grid::get_gpu_stride_u32()) {
		resize(width, height);
	}
}

void Vulkan::shutdown() {
	if (!instance) {
		return;
	}

	if (device) {
		vkDeviceWaitIdle(device);

		if (staging_memory) {
			vkUnmapMemory(device, staging_memory);
			vkFreeMemory(device, staging_memory, nullptr);
			vkDestroyBuffer(device, staging_buffer, nullptr);
			staging_memory = VK_NULL_HANDLE;
			staging_buffer = VK_NULL_HANDLE;
			staging_mapped = nullptr;
		}

		if (stats_memory) {
			vkUnmapMemory(device, stats_memory);
			vkFreeMemory(device, stats_memory, nullptr);
			vkDestroyBuffer(device, stats_buffer, nullptr);
			stats_memory = VK_NULL_HANDLE;
			stats_buffer = VK_NULL_HANDLE;
			stats_mapped = nullptr;
		}

		if (display_memory) {
			vkUnmapMemory(device, display_memory);
			vkFreeMemory(device, display_memory, nullptr);
			vkDestroyBuffer(device, display_buffer, nullptr);
			display_memory = VK_NULL_HANDLE;
			display_buffer = VK_NULL_HANDLE;
			display_mapped = nullptr;
		}

		if (rules_memory) {
			vkUnmapMemory(device, rules_memory);
			vkFreeMemory(device, rules_memory, nullptr);
			vkDestroyBuffer(device, rules_buffer, nullptr);
			rules_memory = VK_NULL_HANDLE;
			rules_buffer = VK_NULL_HANDLE;
			rules_mapped = nullptr;
		}

		if (next_grid_memory) {
			vkFreeMemory(device, next_grid_memory, nullptr);
			vkDestroyBuffer(device, next_grid_buffer, nullptr);
			next_grid_memory = VK_NULL_HANDLE;
			next_grid_buffer = VK_NULL_HANDLE;
		}

		if (current_grid_memory) {
			vkFreeMemory(device, current_grid_memory, nullptr);
			vkDestroyBuffer(device, current_grid_buffer, nullptr);
			current_grid_memory = VK_NULL_HANDLE;
			current_grid_buffer = VK_NULL_HANDLE;
		}

		if (descriptor_pool) {
			vkDestroyDescriptorPool(device, descriptor_pool, nullptr);
			descriptor_pool = VK_NULL_HANDLE;
		}

		if (compute_pipeline) {
			vkDestroyPipeline(device, compute_pipeline, nullptr);
			compute_pipeline = VK_NULL_HANDLE;
		}

		if (pipeline_layout) {
			vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
			pipeline_layout = VK_NULL_HANDLE;
		}

		if (descriptor_set_layout) {
			vkDestroyDescriptorSetLayout(device, descriptor_set_layout, nullptr);
			descriptor_set_layout = VK_NULL_HANDLE;
		}

		if (compute_shader_module) {
			vkDestroyShaderModule(device, compute_shader_module, nullptr);
			compute_shader_module = VK_NULL_HANDLE;
		}

		if (fence) {
			vkDestroyFence(device, fence, nullptr);
			fence = VK_NULL_HANDLE;
		}

		if (command_pool) {
			vkDestroyCommandPool(device, command_pool, nullptr);
			command_pool = VK_NULL_HANDLE;
		}

		vkDestroyDevice(device, nullptr);
		device = VK_NULL_HANDLE;
	}

	vkDestroyInstance(instance, nullptr);
	instance = VK_NULL_HANDLE;

	initialized = false;
}

void Vulkan::update_rules() {
	if (!initialized || !rules_mapped) {
		return;
	}
	active_reach_valid = false;

	const auto& meta = SetManager::get_current_metadata();
	for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
		if (a < meta.attributes.size()) {
			rules_mapped->attr_meta[a].min_val = static_cast<float>(meta.attributes[a].min_val);
			rules_mapped->attr_meta[a].max_val = static_cast<float>(meta.attributes[a].max_val);
			rules_mapped->attr_meta[a].default_val = static_cast<float>(meta.attributes[a].default_val);
			rules_mapped->attr_meta[a].type = (meta.attributes[a].type == AttributeType::Float) ? 1 : 0;
		} else {
			rules_mapped->attr_meta[a].min_val = -32768.0f;
			rules_mapped->attr_meta[a].max_val = 32767.0f;
			rules_mapped->attr_meta[a].default_val = 0.0f;
			rules_mapped->attr_meta[a].type = 0;
		}
	}

	uint32_t current_group_idx = 0;
	uint32_t current_child_idx = 0;
	uint32_t current_rule_idx = 0;
	uint32_t current_var_idx = 0;
	uint32_t current_cond_idx = 0;
	uint32_t current_act_idx = 0;
	uint32_t current_expr_op_idx = 0;
	uint32_t current_mod_idx = 0;
	uint32_t current_high_mat_idx = 0;

	const uint32_t max_mat_id =
		std::min<uint32_t>(65535u, std::max<uint32_t>(255u, MaterialManager::get_max_material_id()));

	auto emit_expr_ops = [&](const std::vector<ExprOp>& ops, uint32_t& out_start, uint32_t& out_count) {
		if (ops.empty() || current_expr_op_idx + ops.size() > 16384u) {
			out_start = 0;
			out_count = 0;
			return;
		}
		out_start = current_expr_op_idx;
		out_count = static_cast<uint32_t>(ops.size());
		for (const auto& op : ops) {
			GpuExprOp& gop = rules_mapped->expr_ops[current_expr_op_idx++];
			gop.type = (static_cast<uint32_t>(op.type) & 0xFFu) |
					   ((static_cast<uint32_t>(op.x_mode) & 0xFFu) << 8u) |
					   ((static_cast<uint32_t>(op.y_mode) & 0xFFu) << 16u) |
					   ((static_cast<uint32_t>(op.attr) & 0xFFu) << 24u);
			gop.dx = static_cast<int32_t>(op.dx);
			gop.dy = static_cast<int32_t>(op.dy);
			gop.val = op.val;
		}
	};

	auto emit_rule = [&](const CompiledRule& r) -> uint32_t {
		if (current_rule_idx >= 4096) {
			return 0xFFFFFFFFu;
		}
		uint32_t rule_id = current_rule_idx++;
		GpuRule& gpu_r = rules_mapped->rules[rule_id];
		gpu_r.variant_start = current_var_idx;
		gpu_r.variant_count = 0;
		gpu_r.chance_scaled = static_cast<uint32_t>(std::clamp(r.chance, 0.0f, 100.0f) * 100000.0f);
		gpu_r.flags = (r.multi_apply ? 1u : 0u) | (r.continue_to_next ? 2u : 0u);

		for (const auto& v : r.variants) {
			if (current_var_idx >= 8192) {
				break;
			}
			gpu_r.variant_count++;

			GpuRuleVariant& gpu_v = rules_mapped->variants[current_var_idx++];
			gpu_v.cond_start = current_cond_idx;
			gpu_v.cond_count = 0;
			gpu_v.act_start = current_act_idx;
			gpu_v.act_count = 0;
			gpu_v.min_dx = static_cast<int32_t>(v.min_dx);
			gpu_v.max_dx = static_cast<int32_t>(v.max_dx);
			gpu_v.min_dy = static_cast<int32_t>(v.min_dy);
			gpu_v.max_dy = static_cast<int32_t>(v.max_dy);
			gpu_v.dyn_flags = (v.dyn_left.enabled ? 1u : 0u) | (v.dyn_right.enabled ? 2u : 0u) |
							  (v.dyn_top.enabled ? 4u : 0u) | (v.dyn_bottom.enabled ? 8u : 0u);
			uint32_t max_l = static_cast<uint32_t>(std::max(0, v.dyn_left.max_dist)) & 0xFFFFu;
			uint32_t max_r = static_cast<uint32_t>(std::max(0, v.dyn_right.max_dist)) & 0xFFFFu;
			uint32_t max_t = static_cast<uint32_t>(std::max(0, v.dyn_top.max_dist)) & 0xFFFFu;
			uint32_t max_b = static_cast<uint32_t>(std::max(0, v.dyn_bottom.max_dist)) & 0xFFFFu;
			gpu_v.dyn_max_lr = max_l | (max_r << 16u);
			gpu_v.dyn_max_tb = max_t | (max_b << 16u);
			gpu_v.pad = 0;
			emit_expr_ops(v.dyn_left.expr_ops, gpu_v.dyn_expr_start[0], gpu_v.dyn_expr_count[0]);
			emit_expr_ops(v.dyn_right.expr_ops, gpu_v.dyn_expr_start[1], gpu_v.dyn_expr_count[1]);
			emit_expr_ops(v.dyn_top.expr_ops, gpu_v.dyn_expr_start[2], gpu_v.dyn_expr_count[2]);
			emit_expr_ops(v.dyn_bottom.expr_ops, gpu_v.dyn_expr_start[3], gpu_v.dyn_expr_count[3]);

			for (const auto& cond : v.conditions) {
				if (current_cond_idx >= 32768) {
					break;
				}
				GpuCondition& gpu_c = rules_mapped->conditions[current_cond_idx++];
				gpu_c.dx = static_cast<int32_t>(cond.dx);
				gpu_c.dy = static_cast<int32_t>(cond.dy);
				gpu_c.coord_modes = (static_cast<uint32_t>(cond.x_mode) & 0xFFu) |
									((static_cast<uint32_t>(cond.y_mode) & 0xFFu) << 8u) |
									(cond.has_attr_cond ? (1u << 16u) : 0u);

				uint32_t high_start = current_high_mat_idx;
				uint32_t high_count = 0;
				for (MaterialID hm : cond.high_allowed) {
					if (current_high_mat_idx < 16384 && high_count < 32767) {
						rules_mapped->high_mat_ids[current_high_mat_idx++] = static_cast<uint32_t>(hm);
						high_count++;
					}
				}
				gpu_c.high_allowed_info =
					(cond.invert_high ? 0x80000000u : 0u) | ((high_count & 0x7FFFu) << 16u) | (high_start & 0xFFFFu);

				for (uint32_t w = 0; w < 8; ++w) {
					uint32_t word = 0;
					for (uint32_t b = 0; b < 32; ++b) {
						if (cond.allowed.test(w * 32 + b)) {
							word |= (1u << b);
						}
					}
					gpu_c.allowed_mask[w] = word;
				}
				for (size_t ac_i = 0; ac_i < MAX_ATTRIBUTES; ++ac_i) {
					const auto& ac = cond.attr_conds[ac_i];
					gpu_c.attr_conds[ac_i].op = static_cast<uint32_t>(ac.op);
					gpu_c.attr_conds[ac_i].attr_index = ac.attr_index;
					if (ac.op != CompareOp::None && !ac.expr_ops.empty()) {
						emit_expr_ops(ac.expr_ops, gpu_c.attr_conds[ac_i].expr_start,
									  gpu_c.attr_conds[ac_i].expr_count);
					} else {
						gpu_c.attr_conds[ac_i].expr_start = 0;
						gpu_c.attr_conds[ac_i].expr_count = 0;
					}
				}
				gpu_v.cond_count++;
			}

			for (const auto& act : v.actions) {
				if (current_act_idx >= 16384) {
					break;
				}
				GpuAction& gpu_a = rules_mapped->actions[current_act_idx++];
				gpu_a.dx = static_cast<int32_t>(act.dx);
				gpu_a.dy = static_cast<int32_t>(act.dy);
				gpu_a.target_material = static_cast<uint32_t>(act.target_material);
				bool has_attr_expr = false;
				for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
					emit_expr_ops(act.attr_expr_ops[a], gpu_a.attr_actions[a].expr_start,
								  gpu_a.attr_actions[a].expr_count);
					if (gpu_a.attr_actions[a].expr_count > 0) {
						has_attr_expr = true;
					}
				}
				gpu_a.flags = (act.updated ? 1u : 0u) | ((static_cast<uint32_t>(act.x_mode) & 0xFFu) << 8u) |
							  ((static_cast<uint32_t>(act.y_mode) & 0xFFu) << 16u) |
							  (has_attr_expr ? (1u << 24u) : 0u);
				gpu_v.act_count++;
			}
		}
		return rule_id;
	};

	std::function<void(uint32_t, const CompiledRuleGroup&)> populate_group = [&](uint32_t grp_slot,
																			   const CompiledRuleGroup& grp) {
		std::vector<uint32_t> child_tokens;
		child_tokens.reserve(grp.children.size());

		for (const auto& child : grp.children) {
			if (!child.is_group) {
				uint32_t r_id = emit_rule(child.rule);
				if (r_id != 0xFFFFFFFFu) {
					child_tokens.emplace_back(r_id);
				}
			} else {
				if (current_group_idx < 4096) {
					uint32_t sub_slot = current_group_idx++;
					populate_group(sub_slot, child.group);
					child_tokens.emplace_back(0x80000000u | sub_slot);
				}
			}
		}

		GpuRuleGroup& gpu_g = rules_mapped->rule_groups[grp_slot];
		gpu_g.rule_start = current_child_idx;
		gpu_g.rule_count = 0;
		for (uint32_t tok : child_tokens) {
			if (current_child_idx >= 8192) {
				break;
			}
			rules_mapped->group_children[current_child_idx++] = tok;
			gpu_g.rule_count++;
		}
		gpu_g.chance_scaled = static_cast<uint32_t>(std::clamp(grp.chance, 0.0f, 100.0f) * 100000.0f);
		gpu_g.flags = (grp.random_order ? 1u : 0u) | (grp.run_all ? 2u : 0u) | (grp.continue_to_next ? 4u : 0u);
	};

	for (uint32_t mat_id = 0; mat_id <= max_mat_id; ++mat_id) {
		const auto& rm = MaterialManager::get_runtime_material(static_cast<MaterialID>(mat_id));
		const auto& def = MaterialManager::get_material(static_cast<MaterialID>(mat_id));
		GpuMaterial& gpu_m = rules_mapped->materials[mat_id];
		gpu_m.color = rm.packed_color;
		gpu_m.group_start = current_group_idx;
		gpu_m.group_count = 0;
		gpu_m.mod_start = current_mod_idx;
		gpu_m.mod_count = 0;
		gpu_m.var_start = current_var_idx;
		gpu_m.var_end = current_var_idx;
		gpu_m.mat_flags = rm.has_dynamic_rules ? 1u : 0u;
		for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
			gpu_m.default_attr[a] = static_cast<float>(def.default_attributes[a]);
		}

		for (size_t m_idx = 0; m_idx < rm.color_modifiers.size(); ++m_idx) {
			if (current_mod_idx >= 512) {
				break;
			}
			const auto& rcm = rm.color_modifiers[m_idx];
			GpuColorModifier& mod = rules_mapped->color_modifiers[current_mod_idx++];
			mod.attr_index = rcm.attr_index;
			mod.attr_min = rcm.attr_min;
			mod.attr_max = rcm.attr_max;
			mod.stop_count = std::min(static_cast<uint32_t>(rcm.gradient.stops.size()), 16u);
			for (uint32_t s = 0; s < mod.stop_count; ++s) {
				mod.stops[s].r = rcm.gradient.stops[s].color[0];
				mod.stops[s].g = rcm.gradient.stops[s].color[1];
				mod.stops[s].b = rcm.gradient.stops[s].color[2];
				mod.stops[s].a = rcm.gradient.stops[s].color[3];
				mod.stops[s].pos = rcm.gradient.stops[s].pos;
				mod.stops[s].pad[0] = 0;
				mod.stops[s].pad[1] = 0;
				mod.stops[s].pad[2] = 0;
			}
			gpu_m.mod_count++;
		}

		uint32_t top_count = 0;
		if (current_group_idx < 4096) {
			top_count = std::min<uint32_t>(static_cast<uint32_t>(rm.rule_groups.size()), 4096u - current_group_idx);
		}
		uint32_t top_start = current_group_idx;
		current_group_idx += top_count;
		gpu_m.group_start = top_start;
		gpu_m.group_count = top_count;

		for (uint32_t g_i = 0; g_i < top_count; ++g_i) {
			populate_group(top_start + g_i, rm.rule_groups[g_i]);
		}
		gpu_m.var_end = current_var_idx;
	}

	for (uint32_t a = 0; a < MAX_ATTRIBUTES; ++a) {
		if (a < meta.attributes.size()) {
			const auto& grad = meta.attributes[a].heatmap_gradient;
			rules_mapped->heatmap_stop_count[a] = std::min(static_cast<uint32_t>(grad.stops.size()), 32u);
			for (uint32_t s = 0; s < rules_mapped->heatmap_stop_count[a]; ++s) {
				rules_mapped->heatmap_stops[a][s].r = grad.stops[s].color[0];
				rules_mapped->heatmap_stops[a][s].g = grad.stops[s].color[1];
				rules_mapped->heatmap_stops[a][s].b = grad.stops[s].color[2];
				rules_mapped->heatmap_stops[a][s].a = grad.stops[s].color[3];
				rules_mapped->heatmap_stops[a][s].pos = grad.stops[s].pos;
				rules_mapped->heatmap_stops[a][s].pad[0] = 0;
				rules_mapped->heatmap_stops[a][s].pad[1] = 0;
				rules_mapped->heatmap_stops[a][s].pad[2] = 0;
			}
		} else {
			rules_mapped->heatmap_stop_count[a] = 0;
		}
	}

	rules_mapped->total_rules = current_rule_idx;
	rules_mapped->total_variants = current_var_idx;
	rules_mapped->total_conditions = current_cond_idx;
	rules_mapped->total_actions = current_act_idx;
	rules_mapped->total_expr_ops = current_expr_op_idx;
	rules_mapped->total_groups = current_group_idx;
}

void Vulkan::step(uint32_t frame_count, bool upload_pending) {
	if (!initialized) {
		return;
	}

	ensure_grid_buffers();

	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
	vkResetFences(device, 1, &fence);

	vkResetCommandBuffer(command_buffer, 0);

	VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(command_buffer, &begin_info);

	VkDeviceSize grid_size_bytes = get_active_grid_bytes();

	if (upload_pending) {
		VkBufferCopy upload_copy{};
		upload_copy.srcOffset = 0;
		upload_copy.dstOffset = 0;
		upload_copy.size = grid_size_bytes;
		vkCmdCopyBuffer(command_buffer, staging_buffer, current_grid_buffer, 1, &upload_copy);

		VkMemoryBarrier upload_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
		upload_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		upload_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
		vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
							 VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
							 &upload_barrier, 0, nullptr, 0, nullptr);
	}

	vkCmdFillBuffer(command_buffer, stats_buffer, 0, sizeof(uint32_t), 0);
	vkCmdFillBuffer(command_buffer, stats_buffer, sizeof(uint32_t) * 10, sizeof(uint32_t) * 4, 0);

	VkBufferCopy copy_region{};
	copy_region.srcOffset = 0;
	copy_region.dstOffset = 0;
	copy_region.size = grid_size_bytes;
	vkCmdCopyBuffer(command_buffer, current_grid_buffer, next_grid_buffer, 1, &copy_region);

	VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
	vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
						 &barrier, 0, nullptr, 0, nullptr);

	vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipeline);
	vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &descriptor_set, 0,
							nullptr);

	const bool reverse_x = (frame_count % 2 == 0);
	const bool reverse_y = (frame_count % 2 == 1);

	const auto& reach = Grid::get_rule_reach();
	uint32_t eff_neg_x = static_cast<uint32_t>(std::max(0, reach.fixed_neg_x));
	uint32_t eff_pos_x = static_cast<uint32_t>(std::max(0, reach.fixed_pos_x));
	uint32_t eff_neg_y = static_cast<uint32_t>(std::max(0, reach.fixed_neg_y));
	uint32_t eff_pos_y = static_cast<uint32_t>(std::max(0, reach.fixed_pos_y));
	bool use_atomic_claims = false;

	if (reach.has_dynamic_rules) {
		if (!upload_pending && active_reach_valid && !reach.has_non_local_dyn && stats_mapped) {
			eff_neg_x = std::max(eff_neg_x, stats_mapped[10]);
			eff_pos_x = std::max(eff_pos_x, stats_mapped[11]);
			eff_neg_y = std::max(eff_neg_y, stats_mapped[12]);
			eff_pos_y = std::max(eff_pos_y, stats_mapped[13]);
		} else {
			eff_neg_x = static_cast<uint32_t>(std::max(0, reach.static_neg_x));
			eff_pos_x = static_cast<uint32_t>(std::max(0, reach.static_pos_x));
			eff_neg_y = static_cast<uint32_t>(std::max(0, reach.static_neg_y));
			eff_pos_y = static_cast<uint32_t>(std::max(0, reach.static_pos_y));
		}
	}

	uint32_t step_x = std::min(width, std::max(1u, eff_neg_x + eff_pos_x + 1u));
	uint32_t step_y = std::min(height, std::max(1u, eff_neg_y + eff_pos_y + 1u));

	if (step_x * step_y > 36u) {
		use_atomic_claims = true;
		step_x = std::min(step_x, 4u);
		step_y = std::min(step_y, 4u);
	}

	GpuPushConstants pc{};
	fill_push_constants(pc);
	pc.pass_type = 0;
	pc.frame_count = frame_count;
	pc.reverse_x = reverse_x ? 1 : 0;
	pc.reverse_y = reverse_y ? 1 : 0;
	pc.step_x = step_x;
	pc.step_y = step_y;
	pc.sim_flags = (use_atomic_claims ? 1u : 0u) | (reach.has_dynamic_rules ? 2u : 0u);

	VkMemoryBarrier phase_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	phase_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
	phase_barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;

	for (uint32_t py_step = 0; py_step < step_y; ++py_step) {
		uint32_t py = reverse_y ? (step_y - 1 - py_step) : py_step;
		for (uint32_t px_step = 0; px_step < step_x; ++px_step) {
			uint32_t px = reverse_x ? (step_x - 1 - px_step) : px_step;

			pc.phase_x = px;
			pc.phase_y = py;

			uint32_t count_x = (width + step_x - 1 - px) / step_x;
			uint32_t count_y = (height + step_y - 1 - py) / step_y;
			if (count_x == 0 || count_y == 0)
				continue;

			vkCmdPushConstants(command_buffer, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);

			uint32_t group_x = (count_x + 15) / 16;
			uint32_t group_y = (count_y + 15) / 16;

			vkCmdDispatch(command_buffer, group_x, group_y, 1);

			vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
								 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &phase_barrier, 0, nullptr, 0, nullptr);
		}
	}

	pc.pass_type = 1;
	vkCmdPushConstants(command_buffer, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);

	uint32_t render_group_x = (width + 15) / 16;
	uint32_t render_group_y = (height + 15) / 16;
	vkCmdDispatch(command_buffer, render_group_x, render_group_y, 1);

	VkMemoryBarrier host_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	host_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	host_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
						 &host_barrier, 0, nullptr, 0, nullptr);

	vkEndCommandBuffer(command_buffer);

	VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit_info.commandBufferCount = 1;
	submit_info.pCommandBuffers = &command_buffer;

	vkQueueSubmit(compute_queue, 1, &submit_info, fence);
	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
	active_reach_valid = true;
}

void Vulkan::write_staging_cell(uint32_t idx, const Cell& cell) {
	if (!staging_mapped) {
		return;
	}
	const uint32_t stride = allocated_stride_u32;
	const uint8_t ac = std::min<uint8_t>(Grid::get_attr_count(), static_cast<uint8_t>(stride - 1));
	uint32_t* dst = static_cast<uint32_t*>(staging_mapped) + static_cast<size_t>(idx) * stride;
	dst[0] = static_cast<uint32_t>(cell.material);
	for (uint8_t a = 0; a < ac; ++a) {
		dst[1 + a] = std::bit_cast<uint32_t>(cell.attrs[a]);
	}
}

void Vulkan::write_staging_material_only(uint32_t idx, uint16_t mat) {
	if (!staging_mapped) {
		return;
	}
	const uint32_t stride = allocated_stride_u32;
	uint32_t* dst = static_cast<uint32_t*>(staging_mapped) + static_cast<size_t>(idx) * stride;
	dst[0] = static_cast<uint32_t>(mat);
}

Cell Vulkan::get_hovered_cell(uint32_t x, uint32_t y) {
	if (!initialized || !stats_mapped) {
		return Cell{};
	}
	if (static_cast<int>(x) == last_sampled_hover_x && static_cast<int>(y) == last_sampled_hover_y) {
		Cell c{};
		c.material = static_cast<MaterialID>(stats_mapped[1] & 0xFFFFu);
		const uint8_t ac = Grid::get_attr_count();
		for (uint8_t a = 0; a < ac; ++a) {
			c.attrs[a] = std::bit_cast<float>(stats_mapped[2 + a]);
		}
		return c;
	}
	Grid::ensure_cpu_synced_from_gpu();
	return Grid::read_cell_at(y * width + x);
}

void Vulkan::upload_grid_from_cpu() {
	if (!initialized || !staging_mapped) {
		return;
	}
	active_reach_valid = false;

	ensure_grid_buffers();

	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
	vkResetFences(device, 1, &fence);

	const uint32_t count = width * height;
	const uint32_t stride = allocated_stride_u32;
	const uint8_t ac = Grid::get_attr_count();
	const MaterialID* src_mats = Grid::get_raw_materials().data();
	const float* src_attrs = Grid::get_raw_attrs().data();
	uint32_t* dst = static_cast<uint32_t*>(staging_mapped);

	if (ac == 0) {
		for (uint32_t i = 0; i < count; ++i) {
			dst[i] = static_cast<uint32_t>(src_mats[i]);
		}
	} else {
		for (uint32_t i = 0; i < count; ++i) {
			uint32_t* cell_dst = dst + static_cast<size_t>(i) * stride;
			cell_dst[0] = static_cast<uint32_t>(src_mats[i]);
			std::memcpy(cell_dst + 1, src_attrs + static_cast<size_t>(i) * ac, ac * sizeof(float));
		}
	}

	VkDeviceSize grid_size_bytes = get_active_grid_bytes();

	vkResetCommandBuffer(command_buffer, 0);

	VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(command_buffer, &begin_info);

	VkBufferCopy copy_region{};
	copy_region.size = grid_size_bytes;
	vkCmdCopyBuffer(command_buffer, staging_buffer, current_grid_buffer, 1, &copy_region);
	vkCmdCopyBuffer(command_buffer, staging_buffer, next_grid_buffer, 1, &copy_region);

	VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
	vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
						 &barrier, 0, nullptr, 0, nullptr);

	vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipeline);
	vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &descriptor_set, 0,
							nullptr);

	GpuPushConstants pc{};
	fill_push_constants(pc);
	pc.pass_type = 3;
	vkCmdPushConstants(command_buffer, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);

	uint32_t render_group_x = (width + 15) / 16;
	uint32_t render_group_y = (height + 15) / 16;
	vkCmdDispatch(command_buffer, render_group_x, render_group_y, 1);

	VkMemoryBarrier host_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	host_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	host_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
						 &host_barrier, 0, nullptr, 0, nullptr);

	vkEndCommandBuffer(command_buffer);

	VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit_info.commandBufferCount = 1;
	submit_info.pCommandBuffers = &command_buffer;

	vkQueueSubmit(compute_queue, 1, &submit_info, fence);
	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
}

void Vulkan::download_grid_to_cpu() {
	if (!initialized || !staging_mapped) {
		return;
	}

	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
	vkResetFences(device, 1, &fence);

	VkDeviceSize grid_size_bytes = get_active_grid_bytes();

	vkResetCommandBuffer(command_buffer, 0);

	VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(command_buffer, &begin_info);

	VkBufferCopy copy_region{};
	copy_region.size = grid_size_bytes;
	vkCmdCopyBuffer(command_buffer, current_grid_buffer, staging_buffer, 1, &copy_region);

	VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0,
						 nullptr, 0, nullptr);

	vkEndCommandBuffer(command_buffer);

	VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit_info.commandBufferCount = 1;
	submit_info.pCommandBuffers = &command_buffer;

	vkQueueSubmit(compute_queue, 1, &submit_info, fence);
	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);

	const uint32_t count = width * height;
	const uint32_t stride = allocated_stride_u32;
	const uint8_t ac = Grid::get_attr_count();
	const uint32_t* src = static_cast<const uint32_t*>(staging_mapped);
	MaterialID* dst_mats = Grid::get_raw_materials_mut().data();
	float* dst_attrs = Grid::get_raw_attrs_mut().data();

	if (ac == 0) {
		for (uint32_t i = 0; i < count; ++i) {
			dst_mats[i] = static_cast<MaterialID>(src[i] & 0xFFFFu);
		}
	} else {
		for (uint32_t i = 0; i < count; ++i) {
			const uint32_t* cell_src = src + static_cast<size_t>(i) * stride;
			dst_mats[i] = static_cast<MaterialID>(cell_src[0] & 0xFFFFu);
			float* dst_a = dst_attrs + static_cast<size_t>(i) * ac;
			for (uint8_t a = 0; a < ac; ++a) {
				dst_a[a] = std::bit_cast<float>(cell_src[1 + a]);
			}
		}
	}
}

void Vulkan::copy_staging_to_grid() {
	if (!initialized || !staging_mapped) {
		return;
	}

	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
	vkResetFences(device, 1, &fence);

	VkDeviceSize size = get_active_grid_bytes();

	vkResetCommandBuffer(command_buffer, 0);

	VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(command_buffer, &begin_info);

	VkBufferCopy copy_region{};
	copy_region.size = size;
	vkCmdCopyBuffer(command_buffer, staging_buffer, current_grid_buffer, 1, &copy_region);
	vkCmdCopyBuffer(command_buffer, staging_buffer, next_grid_buffer, 1, &copy_region);

	vkEndCommandBuffer(command_buffer);

	VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit_info.commandBufferCount = 1;
	submit_info.pCommandBuffers = &command_buffer;

	vkQueueSubmit(compute_queue, 1, &submit_info, fence);
	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
	active_reach_valid = false;
}

void Vulkan::clear() {
	if (!initialized || !staging_mapped || !display_mapped) {
		return;
	}

	ensure_grid_buffers();

	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
	vkResetFences(device, 1, &fence);

	const uint32_t count = width * height;
	const uint32_t stride = allocated_stride_u32;
	const uint8_t ac = Grid::get_attr_count();
	VkDeviceSize size = get_active_grid_bytes();
	Cell empty_cell = Grid::make_empty_cell();
	uint32_t* dst = static_cast<uint32_t*>(staging_mapped);

	if (ac == 0 && empty_cell.material == 0) {
		std::memset(staging_mapped, 0, size);
	} else if (ac == 0) {
		std::fill_n(dst, count, static_cast<uint32_t>(empty_cell.material));
	} else {
		uint32_t pattern[1 + MAX_ATTRIBUTES];
		pattern[0] = static_cast<uint32_t>(empty_cell.material);
		for (uint8_t a = 0; a < ac; ++a) {
			pattern[1 + a] = std::bit_cast<uint32_t>(empty_cell.attrs[a]);
		}
		for (uint32_t i = 0; i < count; ++i) {
			std::memcpy(dst + static_cast<size_t>(i) * stride, pattern, stride * sizeof(uint32_t));
		}
	}

	uint32_t bg_color;
	const auto& meta = SetManager::get_current_metadata();
	if (heatmap_attr_index >= 0 && heatmap_attr_index < static_cast<int>(meta.attributes.size())) {
		float val = empty_cell.get_attr_f(heatmap_attr_index);
		auto col = meta.attributes[heatmap_attr_index].heatmap_gradient.sample(val);
		uint8_t r = static_cast<uint8_t>(std::clamp(col[0] * 255.0f, 0.0f, 255.0f));
		uint8_t g = static_cast<uint8_t>(std::clamp(col[1] * 255.0f, 0.0f, 255.0f));
		uint8_t b = static_cast<uint8_t>(std::clamp(col[2] * 255.0f, 0.0f, 255.0f));
		bg_color = (255u << 24) | (b << 16) | (g << 8) | r;
	} else {
		const auto& rm = MaterialManager::get_runtime_material(0);
		bg_color = compute_cell_color(rm, empty_cell);
	}
	std::fill_n(display_mapped, count, bg_color);

	vkResetCommandBuffer(command_buffer, 0);

	VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(command_buffer, &begin_info);

	VkBufferCopy copy_region{};
	copy_region.size = size;
	vkCmdCopyBuffer(command_buffer, staging_buffer, current_grid_buffer, 1, &copy_region);
	vkCmdCopyBuffer(command_buffer, staging_buffer, next_grid_buffer, 1, &copy_region);
	vkCmdFillBuffer(command_buffer, stats_buffer, 0, STATS_BUFFER_BYTES, 0);

	vkEndCommandBuffer(command_buffer);

	VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit_info.commandBufferCount = 1;
	submit_info.pCommandBuffers = &command_buffer;

	vkQueueSubmit(compute_queue, 1, &submit_info, fence);
	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
	active_reach_valid = false;
}

void Vulkan::refresh_display(bool upload_pending) {
	if (!initialized) {
		return;
	}

	ensure_grid_buffers();

	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
	vkResetFences(device, 1, &fence);

	vkResetCommandBuffer(command_buffer, 0);

	VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(command_buffer, &begin_info);

	VkDeviceSize grid_size_bytes = get_active_grid_bytes();

	if (upload_pending && staging_buffer != VK_NULL_HANDLE) {
		VkBufferCopy upload_copy{};
		upload_copy.srcOffset = 0;
		upload_copy.dstOffset = 0;
		upload_copy.size = grid_size_bytes;
		vkCmdCopyBuffer(command_buffer, staging_buffer, current_grid_buffer, 1, &upload_copy);
		vkCmdCopyBuffer(command_buffer, staging_buffer, next_grid_buffer, 1, &upload_copy);

		VkMemoryBarrier upload_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
		upload_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		upload_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
		vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
							 VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
							 &upload_barrier, 0, nullptr, 0, nullptr);
	}

	vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipeline);
	vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &descriptor_set, 0,
							nullptr);

	GpuPushConstants pc{};
	fill_push_constants(pc);
	pc.pass_type = 3;
	vkCmdPushConstants(command_buffer, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);

	uint32_t render_group_x = (width + 15) / 16;
	uint32_t render_group_y = (height + 15) / 16;
	vkCmdDispatch(command_buffer, render_group_x, render_group_y, 1);

	VkMemoryBarrier host_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	host_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	host_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
						 &host_barrier, 0, nullptr, 0, nullptr);

	vkEndCommandBuffer(command_buffer);

	VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit_info.commandBufferCount = 1;
	submit_info.pCommandBuffers = &command_buffer;

	vkQueueSubmit(compute_queue, 1, &submit_info, fence);
	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
}

uint32_t* Vulkan::get_display_buffer() { return display_mapped; }

uint32_t Vulkan::get_changed_cells() {
	if (stats_mapped) {
		return stats_mapped[0];
	}
	return 0;
}

void Vulkan::keep_awake() {
	if (!initialized || is_integrated) {
		return;
	}

	vkResetFences(device, 1, &fence);
	vkResetCommandBuffer(command_buffer, 0);

	VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(command_buffer, &begin_info);

	vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipeline);
	vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &descriptor_set, 0,
							nullptr);

	GpuPushConstants pc{};
	fill_push_constants(pc);
	pc.pass_type = 2;
	vkCmdPushConstants(command_buffer, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);

	vkCmdDispatch(command_buffer, 1, 1, 1);

	vkEndCommandBuffer(command_buffer);

	VkSubmitInfo submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit_info.commandBufferCount = 1;
	submit_info.pCommandBuffers = &command_buffer;

	vkQueueSubmit(compute_queue, 1, &submit_info, fence);
	vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
}
