#include "player/panel_sdl.h"

#include <stdexcept>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "player/panel.h"

namespace snaggletooth::player {

PanelHost::PanelHost(SDL_Window* window, SDL_Renderer* renderer, SDL_GPUDevice* device,
                     SDL_GPUTextureFormat swapchainFormat)
    : window_(window), gpu_(renderer == nullptr) {
  IMGUI_CHECKVERSION();
  context_ = ImGui::CreateContext();
  ImGui::SetCurrentContext(context_);
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.LogFilename = nullptr;
  stylePanel();
  static_cast<void>(usePlatformFont());
  const float density = SDL_GetWindowPixelDensity(window);
  if (density > 0.0f) ImGui::GetStyle().FontScaleDpi = density;

  const bool platform =
      gpu_ ? ImGui_ImplSDL3_InitForSDLGPU(window) : ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
  if (!platform) {
    ImGui::DestroyContext(context_);
    throw std::runtime_error("the panel's events do not start over SDL");
  }
  bool drawing = false;
  if (gpu_) {
    ImGui_ImplSDLGPU3_InitInfo info;
    info.Device = device;
    info.ColorTargetFormat = swapchainFormat;
    info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    drawing = ImGui_ImplSDLGPU3_Init(&info);
  } else {
    drawing = ImGui_ImplSDLRenderer3_Init(renderer);
  }
  if (!drawing) {
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext(context_);
    throw std::runtime_error(gpu_ ? "the panel cannot draw through the GPU device"
                                  : "the panel cannot draw through SDL's renderer");
  }
}

PanelHost::~PanelHost() {
  ImGui::SetCurrentContext(context_);
  if (open_) ImGui::EndFrame();
  if (gpu_) {
    ImGui_ImplSDLGPU3_Shutdown();
  } else {
    ImGui_ImplSDLRenderer3_Shutdown();
  }
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext(context_);
}

void PanelHost::scaleText(float factor) {
  ImGui::SetCurrentContext(context_);
  // Dear ImGui scales the style's sizes in place, so the panel's style is set
  // afresh and scaled once, whatever factor a call before this one gave.
  ImGuiStyle& style = ImGui::GetStyle();
  const float density = style.FontScaleDpi;
  style = ImGuiStyle();
  stylePanel();
  style.FontScaleDpi = density;
  style.ScaleAllSizes(factor);
  style.FontScaleMain = factor;
}

void PanelHost::sizeInPoints() {
  ImGui::SetCurrentContext(context_);
  ImGui::GetStyle().FontScaleDpi = 1.0f;
}

void PanelHost::event(const SDL_Event& polled) {
  ImGui::SetCurrentContext(context_);
  static_cast<void>(ImGui_ImplSDL3_ProcessEvent(&polled));
}

void PanelHost::begin() {
  ImGui::SetCurrentContext(context_);
  if (open_) ImGui::EndFrame();
  if (gpu_) {
    ImGui_ImplSDLGPU3_NewFrame();
  } else {
    ImGui_ImplSDLRenderer3_NewFrame();
  }
  ImGui_ImplSDL3_NewFrame();
  // The framebuffer's pixels over the window's points, measured, so the drawing
  // fills a high-density window as it fills one of a pixel a point; the backend
  // takes the display's scale on the Mac, which a new window does not always
  // report as its own.
  int width = 0;
  int height = 0;
  int pixelsWide = 0;
  int pixelsHigh = 0;
  if (SDL_GetWindowSize(window_, &width, &height) && SDL_GetWindowSizeInPixels(window_, &pixelsWide, &pixelsHigh) &&
      width > 0 && height > 0) {
    ImGui::GetIO().DisplayFramebufferScale =
        ImVec2(static_cast<float>(pixelsWide) / static_cast<float>(width),
               static_cast<float>(pixelsHigh) / static_cast<float>(height));
  }
  ImGui::NewFrame();
  open_ = true;
}

void PanelHost::end(SDL_Renderer* renderer) {
  ImGui::SetCurrentContext(context_);
  if (!open_) return;
  ImGui::Render();
  open_ = false;
  // The draw data is in the window's points and the renderer draws in its pixels;
  // the backend scales its clip rectangles and leaves the vertices to the
  // renderer's own scale, which is set to the framebuffer scale for the draw and
  // put back after it.
  const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
  float scaleX = 1.0f;
  float scaleY = 1.0f;
  SDL_GetRenderScale(renderer, &scaleX, &scaleY);
  SDL_SetRenderScale(renderer, scale.x, scale.y);
  ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
  SDL_SetRenderScale(renderer, scaleX, scaleY);
}

void PanelHost::prepare(SDL_GPUCommandBuffer* command) {
  ImGui::SetCurrentContext(context_);
  if (open_) {
    ImGui::Render();
    open_ = false;
  }
  ImDrawData* data = ImGui::GetDrawData();
  if (data != nullptr) ImGui_ImplSDLGPU3_PrepareDrawData(data, command);
}

void PanelHost::draw(SDL_GPUCommandBuffer* command, SDL_GPURenderPass* pass) {
  ImGui::SetCurrentContext(context_);
  ImDrawData* data = ImGui::GetDrawData();
  if (data != nullptr) ImGui_ImplSDLGPU3_RenderDrawData(data, command, pass);
}

}  // namespace snaggletooth::player
