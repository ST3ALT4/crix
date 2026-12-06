#include "visualizer/vk_context.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <set>
#include <algorithm>
#include <limits>

static const std::vector<const char *> deviceExtensions = {
    VK_KHR_SWAPCHAIN_EXTENSION_NAME
};

VulkanContext::VulkanContext(int width, int height, const std::string &title) {
  initWindow(width, height, title);
  initVulkan();
}

VulkanContext::~VulkanContext() {
  cleanupSwapChain();

  if (m_commandPool) m_device.destroyCommandPool(m_commandPool);
  if (m_device) m_device.destroy();
  if (m_surface) m_instance.destroySurfaceKHR(m_surface);
  if (m_instance) m_instance.destroy();

  for (auto *c : m_cursors) {
    if (c) SDL_DestroyCursor(c);
  }
  m_cursors.fill(nullptr);

  if (m_window) {
    SDL_DestroyWindow(m_window);
    SDL_Quit();
  }
}

bool VulkanContext::shouldClose() const {
  return m_shouldClose;
}

bool VulkanContext::pollEvents() {
  SDL_Event event;
  while (SDL_PollEvent(&event)) {
    // Forward every event to ImGui first
    extern void ImGui_ImplSDL3_ProcessEvent(const SDL_Event *);
    ImGui_ImplSDL3_ProcessEvent(&event);

    if (event.type == SDL_EVENT_QUIT) {
      m_shouldClose = true;
    } else if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
               event.type == SDL_EVENT_WINDOW_RESIZED) {
      m_framebufferResized = true;
    } else if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
      m_displayScaleChanged = true;
      m_displayScale = m_window ? SDL_GetWindowDisplayScale(m_window) : 1.0f;
    } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
      m_scrollDeltaY += event.wheel.y;
    } else if (event.type == SDL_EVENT_KEY_DOWN &&
               event.key.scancode == SDL_SCANCODE_ESCAPE) {
      m_escapePressed = true;
    }
  }
  return !m_shouldClose;
}

void VulkanContext::setWindowTitle(const std::string &title) {
  if (m_window) SDL_SetWindowTitle(m_window, title.c_str());
}

void VulkanContext::setCursor(CursorKind kind) {
  if (kind == m_activeCursor) return;
  size_t idx = static_cast<size_t>(kind);
  if (idx >= m_cursors.size()) return;
  if (m_cursors[idx]) {
    SDL_SetCursor(m_cursors[idx]);
    m_activeCursor = kind;
  }
}

void VulkanContext::setClipboardText(const std::string &text) {
  SDL_SetClipboardText(text.c_str());
}

bool VulkanContext::consumeFramebufferResized() {
  bool v = m_framebufferResized;
  m_framebufferResized = false;
  return v;
}

bool VulkanContext::consumeDisplayScaleChanged(float &outScale) {
  if (!m_displayScaleChanged) return false;
  m_displayScaleChanged = false;
  outScale = m_displayScale;
  return true;
}

bool VulkanContext::consumeEscapePressed() {
  bool v = m_escapePressed;
  m_escapePressed = false;
  return v;
}

float VulkanContext::consumeScrollDeltaY() {
  float v = m_scrollDeltaY;
  m_scrollDeltaY = 0.0f;
  return v;
}

static std::string resolve_dialog_location(const std::string &loc) {
  if (loc.empty()) return "";
  std::error_code ec;
  std::filesystem::path p = std::filesystem::absolute(loc, ec);
  if (ec) return loc;
  std::string s = p.lexically_normal().string();
  if (std::filesystem::is_directory(p, ec) && !s.empty() && s.back() != '/') {
    s.push_back('/');
  }
  return s;
}

void SDLCALL VulkanContext::onDialogComplete(void *userdata, const char * const *filelist, int filter) {
  (void)filter;
  auto *dctx = static_cast<DialogContext *>(userdata);
  if (!dctx) return;
  if (dctx->ctx) {
    dctx->ctx->m_dialogActive.store(false);
    if (!filelist) {
      std::cerr << "[CRIX] Native file dialog error: " << SDL_GetError() << "\n";
    } else if (filelist[0]) {
      std::lock_guard<std::mutex> lk(dctx->ctx->m_dialogMutex);
      dctx->ctx->m_pendingDialogs.push_back({dctx->tag, filelist[0]});
    }
  }
  delete dctx;
}

void VulkanContext::showOpenFileDialog(const std::string &tag,
                                         const SDL_DialogFileFilter *filters,
                                         int nfilters,
                                         const std::string &defaultLocation) {
  if (m_dialogActive.exchange(true)) return;
  auto *dctx = new DialogContext{this, tag};
  std::string resolved = resolve_dialog_location(defaultLocation);
  const char *defLoc = resolved.empty() ? nullptr : resolved.c_str();
  // Pass nullptr for parent window to avoid Wayland modal/xdg-exporter deadlocks
  SDL_ShowOpenFileDialog(onDialogComplete, dctx, nullptr, filters, nfilters, defLoc, false);
}

void VulkanContext::showSaveFileDialog(const std::string &tag,
                                         const SDL_DialogFileFilter *filters,
                                         int nfilters,
                                         const std::string &defaultLocation) {
  if (m_dialogActive.exchange(true)) return;
  auto *dctx = new DialogContext{this, tag};
  std::string resolved = resolve_dialog_location(defaultLocation);
  const char *defLoc = resolved.empty() ? nullptr : resolved.c_str();
  SDL_ShowSaveFileDialog(onDialogComplete, dctx, nullptr, filters, nfilters, defLoc);
}

bool VulkanContext::consumeDialogResult(std::string &outTag, std::string &outPath) {
  std::lock_guard<std::mutex> lk(m_dialogMutex);
  if (m_pendingDialogs.empty()) return false;
  outTag = m_pendingDialogs.front().tag;
  outPath = m_pendingDialogs.front().path;
  m_pendingDialogs.erase(m_pendingDialogs.begin());
  return true;
}

void VulkanContext::initWindow(int width, int height, const std::string &title) {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    throw std::runtime_error(std::string("Failed to initialize SDL3: ") + SDL_GetError());
  }

  m_window = SDL_CreateWindow(title.c_str(), width, height,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!m_window) {
    throw std::runtime_error(std::string("Failed to create SDL3 window: ") + SDL_GetError());
  }
  SDL_SetWindowMinimumSize(m_window, 960, 600);
  m_displayScale = SDL_GetWindowDisplayScale(m_window);

  m_cursors[static_cast<size_t>(CursorKind::DEFAULT)] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
  m_cursors[static_cast<size_t>(CursorKind::POINTER)] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
  m_cursors[static_cast<size_t>(CursorKind::MOVE)]    = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE);
  m_cursors[static_cast<size_t>(CursorKind::TEXT)]    = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
}

void VulkanContext::initVulkan() {
  createInstance();
  createSurface();
  pickPhysicalDevice();
  createLogicalDevice();
  createSwapChain();
  createImageViews();
  createCommandPool();
}

void VulkanContext::createInstance() {
  vk::ApplicationInfo appInfo(
      "CRIX Visualizer",
      VK_MAKE_VERSION(1, 0, 0),
      "CRIX Engine",
      VK_MAKE_VERSION(1, 0, 0),
      VK_API_VERSION_1_2
  );

  uint32_t extCount = 0;
  const char *const *sdlExts = SDL_Vulkan_GetInstanceExtensions(&extCount);
  std::vector<const char *> extensions(sdlExts, sdlExts + extCount);

  vk::InstanceCreateInfo createInfo({}, &appInfo, 0, nullptr, static_cast<uint32_t>(extensions.size()), extensions.data());
  m_instance = vk::createInstance(createInfo);
}

void VulkanContext::createSurface() {
  VkSurfaceKHR rawSurface;
  if (!SDL_Vulkan_CreateSurface(m_window, static_cast<VkInstance>(m_instance),
                                nullptr, &rawSurface)) {
    throw std::runtime_error(std::string("Failed to create Vulkan surface via SDL3: ") +
                             SDL_GetError());
  }
  m_surface = rawSurface;
}

QueueFamilyIndices VulkanContext::findQueueFamilies(vk::PhysicalDevice device) {
  QueueFamilyIndices indices;
  auto queueFamilies = device.getQueueFamilyProperties();

  uint32_t i = 0;
  for (const auto &qf : queueFamilies) {
    if (qf.queueFlags & vk::QueueFlagBits::eGraphics) {
      indices.graphicsFamily = i;
    }
    if (device.getSurfaceSupportKHR(i, m_surface)) {
      indices.presentFamily = i;
    }
    if (indices.isComplete()) break;
    i++;
  }
  return indices;
}

SwapChainSupportDetails VulkanContext::querySwapChainSupport(vk::PhysicalDevice device) {
  SwapChainSupportDetails details;
  details.capabilities = device.getSurfaceCapabilitiesKHR(m_surface);
  details.formats = device.getSurfaceFormatsKHR(m_surface);
  details.presentModes = device.getSurfacePresentModesKHR(m_surface);
  return details;
}

void VulkanContext::pickPhysicalDevice() {
  auto devices = m_instance.enumeratePhysicalDevices();
  if (devices.empty()) {
    throw std::runtime_error("Failed to find GPUs with Vulkan support.");
  }

  for (const auto &device : devices) {
    auto indices = findQueueFamilies(device);
    if (indices.isComplete()) {
      auto swapChainSupport = querySwapChainSupport(device);
      if (!swapChainSupport.formats.empty() && !swapChainSupport.presentModes.empty()) {
        m_physicalDevice = device;
        break;
      }
    }
  }

  if (!m_physicalDevice) {
    throw std::runtime_error("Failed to find a suitable GPU.");
  }
}

void VulkanContext::createLogicalDevice() {
  auto indices = findQueueFamilies(m_physicalDevice);

  std::vector<vk::DeviceQueueCreateInfo> queueCreateInfos;
  std::set<uint32_t> uniqueQueueFamilies = {indices.graphicsFamily.value(), indices.presentFamily.value()};

  float queuePriority = 1.0f;
  for (uint32_t queueFamily : uniqueQueueFamilies) {
    queueCreateInfos.emplace_back(vk::DeviceQueueCreateFlags(), queueFamily, 1, &queuePriority);
  }

  vk::PhysicalDeviceFeatures deviceFeatures{};
  vk::DeviceCreateInfo createInfo(
      {},
      static_cast<uint32_t>(queueCreateInfos.size()), queueCreateInfos.data(),
      0, nullptr,
      static_cast<uint32_t>(deviceExtensions.size()), deviceExtensions.data(),
      &deviceFeatures
  );

  m_device = m_physicalDevice.createDevice(createInfo);
  m_graphicsQueueFamily = indices.graphicsFamily.value();
  m_graphicsQueue = m_device.getQueue(indices.graphicsFamily.value(), 0);
  m_presentQueue = m_device.getQueue(indices.presentFamily.value(), 0);
}

vk::SurfaceFormatKHR VulkanContext::chooseSwapSurfaceFormat(const std::vector<vk::SurfaceFormatKHR> &availableFormats) {
  for (const auto &availableFormat : availableFormats) {
    if (availableFormat.format == vk::Format::eB8G8R8A8Srgb &&
        availableFormat.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) {
      return availableFormat;
    }
  }
  return availableFormats[0];
}

vk::PresentModeKHR VulkanContext::chooseSwapPresentMode(const std::vector<vk::PresentModeKHR> &availablePresentModes) {
  (void)availablePresentModes;
  return vk::PresentModeKHR::eFifo;
}

vk::Extent2D VulkanContext::chooseSwapExtent(const vk::SurfaceCapabilitiesKHR &capabilities) {
  if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max()) {
    return capabilities.currentExtent;
  }
  int width, height;
  SDL_GetWindowSizeInPixels(m_window, &width, &height);

  vk::Extent2D actualExtent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
  actualExtent.width = std::clamp(actualExtent.width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
  actualExtent.height = std::clamp(actualExtent.height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
  return actualExtent;
}

void VulkanContext::createSwapChain() {
  SwapChainSupportDetails swapChainSupport = querySwapChainSupport(m_physicalDevice);

  vk::SurfaceFormatKHR surfaceFormat = chooseSwapSurfaceFormat(swapChainSupport.formats);
  vk::PresentModeKHR presentMode = chooseSwapPresentMode(swapChainSupport.presentModes);
  vk::Extent2D extent = chooseSwapExtent(swapChainSupport.capabilities);

  uint32_t imageCount = swapChainSupport.capabilities.minImageCount + 1;
  if (swapChainSupport.capabilities.maxImageCount > 0 && imageCount > swapChainSupport.capabilities.maxImageCount) {
    imageCount = swapChainSupport.capabilities.maxImageCount;
  }

  QueueFamilyIndices indices = findQueueFamilies(m_physicalDevice);
  uint32_t queueFamilyIndices[] = {indices.graphicsFamily.value(), indices.presentFamily.value()};

  vk::SwapchainCreateInfoKHR createInfo(
      {},
      m_surface,
      imageCount,
      surfaceFormat.format,
      surfaceFormat.colorSpace,
      extent,
      1,
      vk::ImageUsageFlagBits::eColorAttachment
  );

  if (indices.graphicsFamily != indices.presentFamily) {
    createInfo.imageSharingMode = vk::SharingMode::eConcurrent;
    createInfo.queueFamilyIndexCount = 2;
    createInfo.pQueueFamilyIndices = queueFamilyIndices;
  } else {
    createInfo.imageSharingMode = vk::SharingMode::eExclusive;
  }

  createInfo.preTransform = swapChainSupport.capabilities.currentTransform;
  createInfo.compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque;
  createInfo.presentMode = presentMode;
  createInfo.clipped = VK_TRUE;

  m_swapChain = m_device.createSwapchainKHR(createInfo);
  m_swapChainImages = m_device.getSwapchainImagesKHR(m_swapChain);
  m_swapChainImageFormat = surfaceFormat.format;
  m_swapChainExtent = extent;
}

void VulkanContext::createImageViews() {
  m_swapChainImageViews.resize(m_swapChainImages.size());

  for (size_t i = 0; i < m_swapChainImages.size(); i++) {
    vk::ImageViewCreateInfo createInfo(
        {},
        m_swapChainImages[i],
        vk::ImageViewType::e2D,
        m_swapChainImageFormat,
        vk::ComponentMapping{},
        vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1)
    );
    m_swapChainImageViews[i] = m_device.createImageView(createInfo);
  }
}

void VulkanContext::createCommandPool() {
  QueueFamilyIndices queueFamilyIndices = findQueueFamilies(m_physicalDevice);

  vk::CommandPoolCreateInfo poolInfo(
      vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
      queueFamilyIndices.graphicsFamily.value()
  );
  m_commandPool = m_device.createCommandPool(poolInfo);
}

void VulkanContext::cleanupSwapChain() {
  for (auto imageView : m_swapChainImageViews) {
    m_device.destroyImageView(imageView);
  }
  m_swapChainImageViews.clear();

  if (m_swapChain) {
    m_device.destroySwapchainKHR(m_swapChain);
    m_swapChain = nullptr;
  }
}

void VulkanContext::recreateSwapChain() {
  int width = 0, height = 0;
  SDL_GetWindowSizeInPixels(m_window, &width, &height);
  while ((width == 0 || height == 0) && !m_shouldClose) {
    SDL_Event ev;
    if (SDL_WaitEvent(&ev)) {
      extern void ImGui_ImplSDL3_ProcessEvent(const SDL_Event *);
      ImGui_ImplSDL3_ProcessEvent(&ev);
      if (ev.type == SDL_EVENT_QUIT) {
        m_shouldClose = true;
        return;
      }
    }
    SDL_GetWindowSizeInPixels(m_window, &width, &height);
  }

  m_device.waitIdle();
  cleanupSwapChain();
  createSwapChain();
  createImageViews();
}
