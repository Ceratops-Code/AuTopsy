// libmpv owns decoding; this boundary owns its library and player lifetime.
#include "PlayVideoMedia.h"
#include "SyncVideoPlayback.h"
#include "RenderVideoComposition.h"
#include <mpv/client.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/window.h>
#ifdef _WIN32
#include <wx/msw/wrapwin.h>
#else
#include <dlfcn.h>
#include <mpv/render.h>
#include <wx/dcclient.h>
#include <wx/image.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#endif
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
std::string Utf8(const wxString &text)
{
   const auto bytes = text.ToUTF8();
   return {bytes.data(), bytes.length()};
}
struct UnloadLibrary {
   void operator()(void *handle) const
   {
      if (handle)
#ifdef _WIN32
         FreeLibrary(static_cast<HMODULE>(handle));
#else
         dlclose(handle);
#endif
   }
};

// Windows ships libmpv beside the executable; Ubuntu supplies its versioned ABI.
class MpvApi final {
   std::unique_ptr<void, UnloadLibrary> mLibrary;

   template<typename Function>
   Function Symbol(const char *name)
   {
#ifdef _WIN32
      auto address = GetProcAddress(static_cast<HMODULE>(mLibrary.get()), name);
#else
      auto address = dlsym(mLibrary.get(), name);
#endif
      if (!address)
         throw std::runtime_error{ std::string{ "libmpv is missing " } + name };
      return reinterpret_cast<Function>(address);
   }

public:
   decltype(&mpv_client_api_version) version{};
   decltype(&mpv_create) create{};
   decltype(&mpv_initialize) initialize{};
   decltype(&mpv_terminate_destroy) destroy{};
   decltype(&mpv_set_option_string) option{};
   decltype(&mpv_set_option) typedOption{};
   decltype(&mpv_get_property) get{};
   decltype(&mpv_set_property) set{};
   decltype(&mpv_set_property_string) setPropertyString{};
   decltype(&mpv_command) command{};
   decltype(&mpv_wait_event) wait{};
   decltype(&mpv_error_string) error{};
   decltype(&mpv_free) free{};
#ifndef _WIN32
   decltype(&mpv_render_context_create) createRender{};
   decltype(&mpv_render_context_free) freeRender{};
   decltype(&mpv_render_context_update) updateRender{};
   decltype(&mpv_render_context_render) render{};
#endif

   MpvApi()
   {
#ifdef _WIN32
      wxFileName library{ wxStandardPaths::Get().GetExecutablePath() };
      library.SetFullName("libmpv-2.dll");
      mLibrary.reset(LoadLibraryExW(library.GetFullPath().wc_str(), nullptr,
         LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS));
      if (!mLibrary)
         throw std::runtime_error{ "Cannot load " + Utf8(library.GetFullPath()) +
            " (Windows error " + std::to_string(GetLastError()) + ")." };
#else
      mLibrary.reset(dlopen("libmpv.so.2", RTLD_NOW | RTLD_LOCAL));
      if (!mLibrary)
         throw std::runtime_error{ std::string{"Cannot load the Ubuntu libmpv library: "} + dlerror() };
#endif

      version = Symbol<decltype(version)>("mpv_client_api_version");
      create = Symbol<decltype(create)>("mpv_create");
      initialize = Symbol<decltype(initialize)>("mpv_initialize");
      destroy = Symbol<decltype(destroy)>("mpv_terminate_destroy");
      option = Symbol<decltype(option)>("mpv_set_option_string");
      typedOption = Symbol<decltype(typedOption)>("mpv_set_option");
      get = Symbol<decltype(get)>("mpv_get_property");
      set = Symbol<decltype(set)>("mpv_set_property");
      setPropertyString = Symbol<decltype(setPropertyString)>("mpv_set_property_string");
      command = Symbol<decltype(command)>("mpv_command");
      wait = Symbol<decltype(wait)>("mpv_wait_event");
      error = Symbol<decltype(error)>("mpv_error_string");
      free = Symbol<decltype(free)>("mpv_free");
#ifndef _WIN32
      createRender = Symbol<decltype(createRender)>("mpv_render_context_create");
      freeRender = Symbol<decltype(freeRender)>("mpv_render_context_free");
      updateRender = Symbol<decltype(updateRender)>("mpv_render_context_update");
      render = Symbol<decltype(render)>("mpv_render_context_render");
#endif
      if ((version() >> 16) != (MPV_CLIENT_API_VERSION >> 16))
         throw std::runtime_error{ "The libmpv library and development headers "
            "have incompatible client API versions." };
   }

   void Check(int result, const char *operation) const
   {
      if (result < 0)
         throw std::runtime_error{ std::string{ operation } + ": " + error(result) };
   }
};

}
namespace VideoPreview {
class VideoMediaPlayer::Impl final {
   friend class VideoMediaPlayer;
   // Member order ensures the player is destroyed before libmpv is unloaded.
   MpvApi mApi;
   std::unique_ptr<mpv_handle, decltype(&mpv_terminate_destroy)>
      mHandle{ nullptr, nullptr };
#ifndef _WIN32
   std::unique_ptr<mpv_render_context, decltype(&mpv_render_context_free)>
      mRender{ nullptr, nullptr };
   wxWindow *mSurface{};
   wxBitmap mPicture;
   std::mutex mFrameMutex;
   int mRenderWidth{1}, mRenderHeight{1};
   // A source or size change invalidates any frame rendering in flight.
   uint64_t mRenderGeneration{};
   std::vector<unsigned char> mRenderedPixels;
   std::exception_ptr mRenderError;
   std::atomic<bool> mStopRender{false};
   std::thread mRenderThread;

   void RenderLinuxVideoFrames()
   {
      // libmpv's control calls can wait for its renderer. Never hold the
      // frame mutex while calling libmpv, or wait on the GUI to render.
      std::optional<uint64_t> renderedGeneration;
      std::vector<unsigned char> pixels, rgb;
      try {
         while (!mStopRender) {
            int dimensions[2];
            uint64_t generation;
            {
               std::lock_guard lock{mFrameMutex};
               dimensions[0] = mRenderWidth;
               dimensions[1] = mRenderHeight;
               generation = mRenderGeneration;
            }
            const bool updated = mApi.updateRender(mRender.get()) & MPV_RENDER_UPDATE_FRAME;
            if (updated || renderedGeneration != generation) {
               constexpr size_t Alignment = 64;
               const auto width = size_t(dimensions[0]), height = size_t(dimensions[1]);
               size_t stride = (width * 4 + Alignment - 1) & ~(Alignment - 1);
               const size_t bytes = stride * height;
               pixels.resize(bytes + Alignment - 1);
               size_t available = pixels.size();
               void *aligned = pixels.data();
               if (!std::align(Alignment, bytes, aligned, available))
                  throw std::runtime_error("Cannot align the preview frame.");
               char format[]{"rgb0"};
               int waitForDisplayTime{};
               mpv_render_param output[]{
                  {MPV_RENDER_PARAM_SW_SIZE, dimensions}, {MPV_RENDER_PARAM_SW_FORMAT, format},
                  {MPV_RENDER_PARAM_SW_STRIDE, &stride}, {MPV_RENDER_PARAM_SW_POINTER, aligned},
                  {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &waitForDisplayTime},
                  {MPV_RENDER_PARAM_INVALID, nullptr}
               };
               if (mApi.render(mRender.get(), output) >= 0) {
                  rgb.resize(width * height * 3);
                  auto *destination = rgb.data();
                  for (size_t row = 0; row < height; ++row) {
                     const auto *source = static_cast<const unsigned char *>(aligned) + row * stride;
                     for (size_t column = 0; column < width; ++column, source += 4) {
                        *destination++ = source[0];
                        *destination++ = source[1];
                        *destination++ = source[2];
                     }
                  }
                  renderedGeneration = generation;
                  std::lock_guard lock{mFrameMutex};
                  if (mRenderGeneration == generation)
                     mRenderedPixels.swap(rgb);
               }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
         }
      }
      catch (...) {
         std::lock_guard lock{mFrameMutex};
         mRenderError = std::current_exception();
      }
   }

   void PaintLinuxVideoFrame(wxPaintEvent &)
   {
      wxPaintDC dc{mSurface};
      dc.SetBackground(*wxBLACK_BRUSH);
      dc.Clear();
      const auto size = mSurface->GetClientSize();
      if (!mLoaded || size.x <= 0 || size.y <= 0) return;

      std::vector<unsigned char> rgb;
      {
         std::lock_guard lock{mFrameMutex};
         if (mRenderWidth == size.x && mRenderHeight == size.y)
            rgb.swap(mRenderedPixels);
      }
      if (!rgb.empty()) {
         wxImage frame{size.x, size.y, false};
         if (frame.IsOk()) {
            std::copy(rgb.begin(), rgb.end(), frame.GetData());
            mPicture = wxBitmap{frame};
         }
      }
      if (mPicture.IsOk() && mPicture.GetSize() == size)
         dc.DrawBitmap(mPicture, 0, 0);
   }
#endif
   bool mLoaded{};
   wxString mRequestedPath;
   VideoEditing::VideoFrameCrop mCrop;
   std::string mAppliedCrop;

   bool ApplyCrop()
   {
      if (!mLoaded) return false;
      // An empty value restores the source's ordinary container crop. "0x0"
      // is not a valid rectangle in the bundled player's option parser.
      std::string geometry;
      if (!(mCrop == VideoEditing::VideoFrameCrop{})) {
         const auto width = Number("video-params/w"), height = Number("video-params/h");
         const auto rotation = Number("video-params/rotate").value_or(0);
         if (!width || !height) return false;
         if (!std::isfinite(*width) || !std::isfinite(*height) ||
             !std::isfinite(rotation) || *width < 1 || *height < 1 ||
             *width > 65536 || *height > 65536 || std::abs(rotation) > 360000)
            throw std::runtime_error("The decoder has no usable crop geometry.");
         const auto rect = VideoEditing::CalculateVideoCropRectangle(
            mCrop, int(std::llround(*width)), int(std::llround(*height)), int(std::llround(rotation)));
         geometry = std::to_string(rect.width) + "x" + std::to_string(rect.height) +
            "+" + std::to_string(rect.x) + "+" + std::to_string(rect.y);
      }
      if (geometry == mAppliedCrop) return true;
      // The typed string API expects a pointer to a string pointer. Use the
      // dedicated setter so crop geometry always crosses the DLL as a C string.
      mApi.Check(mApi.setPropertyString(mHandle.get(), "video-crop", geometry.c_str()),
         "Applying picture crop");
      mAppliedCrop = geometry;
      return true;
   }

   std::optional<double> Number(const char *name)
   {
      double value{};
      const int result = mApi.get(mHandle.get(), name, MPV_FORMAT_DOUBLE, &value);
      if (result == MPV_ERROR_PROPERTY_UNAVAILABLE)
         return {};
      mApi.Check(result, name);
      return value;
   }

   bool Flag(const char *name)
   {
      int value{};
      mApi.Check(mApi.get(mHandle.get(), name, MPV_FORMAT_FLAG, &value), name);
      return value != 0;
   }

   void ReadEvents()
   {
      // A bounded drain prevents a busy decoder from starving the GUI loop.
      for (int i = 0; i != 256; ++i) {
         const auto *event = mApi.wait(mHandle.get(), 0.0);
         if (event->event_id == MPV_EVENT_NONE)
            return;
         if (event->event_id == MPV_EVENT_FILE_LOADED) {
            char *loaded{};
            mApi.Check(mApi.get(mHandle.get(), "path", MPV_FORMAT_STRING, &loaded), "Reading loaded video path");
            const std::unique_ptr<char, decltype(&mpv_free)> path{loaded, mApi.free};
            if (!path || !wxFileName(wxString::FromUTF8(path.get())).SameAs(wxFileName(mRequestedPath))) continue;
            int64_t videoId{};
            const int result = mApi.get(mHandle.get(), "vid",
               MPV_FORMAT_INT64, &videoId);
            if (result < 0 || videoId <= 0)
               throw std::runtime_error{ "The selected file has no playable video stream." };
            mLoaded = true;
#ifndef _WIN32
            {
               std::lock_guard lock{mFrameMutex};
               ++mRenderGeneration;
               mRenderedPixels.clear();
            }
#endif
         }
         else if (event->event_id == MPV_EVENT_END_FILE) {
            const auto *end = static_cast<const mpv_event_end_file *>(event->data);
            if (end && end->reason == MPV_END_FILE_REASON_ERROR)
               mApi.Check(end->error, "Loading video");
         }
         else if (event->event_id == MPV_EVENT_SHUTDOWN)
            throw std::runtime_error{ "The video player shut down unexpectedly." };
      }
   }

public:
   Impl(wxWindow &surface, const wxString &path)
   {
      mHandle.get_deleter() = mApi.destroy;
      mHandle.reset(mApi.create());
      if (!mHandle)
         throw std::runtime_error{ "Cannot create the video player." };

      const std::pair<const char *, const char *> options[] = {
         { "config", "no" }, { "load-scripts", "no" }, { "ytdl", "no" },
         { "audio", "no" }, { "sub", "no" }, { "terminal", "no" },
         { "input-default-bindings", "no" }, { "input-vo-keyboard", "no" },
         { "input-cursor", "no" }, { "idle", "yes" },
         { "osc", "no" }, { "osd-level", "0" },
         { "gpu-shader-cache", "no" }, { "cache-on-disk", "no" },
         { "save-position-on-quit", "no" },
         { "keep-open", "yes" }, { "pause", "yes" }, { "hr-seek", "yes" },
#ifdef _WIN32
         { "hwdec", "auto" }, { "profile", "fast" }, { "gpu-context", "d3d11" }
#else
         { "hwdec", "no" }, { "profile", "fast" }, { "vo", "libmpv" }
#endif
      };
      for (const auto &entry : options)
         mApi.Check(mApi.option(mHandle.get(), entry.first, entry.second), entry.first);

#ifdef _WIN32
      // mpv's Win32 embedding contract requires an unsigned 32-bit HWND value.
      const auto window = static_cast<uint32_t>(
         reinterpret_cast<uintptr_t>(surface.GetHandle()));
      int64_t windowId = window;
      mApi.Check(mApi.typedOption(mHandle.get(), "wid", MPV_FORMAT_INT64, &windowId),
         "Setting video window");
#endif
      mApi.Check(mApi.initialize(mHandle.get()), "Initializing video player");

#ifndef _WIN32
      mRender.get_deleter() = mApi.freeRender;
      char apiType[]{MPV_RENDER_API_TYPE_SW};
      mpv_render_param renderOptions[]{
         {MPV_RENDER_PARAM_API_TYPE, apiType}, {MPV_RENDER_PARAM_INVALID, nullptr}
      };
      mpv_render_context *context{};
      mApi.Check(mApi.createRender(&context, mHandle.get(), renderOptions), "Initializing the preview renderer");
      mRender.reset(context);
      mSurface = &surface;
      const auto initialSize = surface.GetClientSize();
      mRenderWidth = std::max(1, initialSize.x);
      mRenderHeight = std::max(1, initialSize.y);
      mRenderThread = std::thread(&Impl::RenderLinuxVideoFrames, this);
      try {
         OpenFile(path);
         mSurface->Bind(wxEVT_PAINT, &Impl::PaintLinuxVideoFrame, this);
      }
      catch (...) {
         mStopRender = true;
         mRenderThread.join();
         throw;
      }
#else
      OpenFile(path);
#endif
   }

#ifndef _WIN32
   ~Impl()
   {
      // Join before either the render context or player handle is destroyed.
      mStopRender = true;
      if (mRenderThread.joinable())
         mRenderThread.join();
   }
#endif

   void OpenFile(const wxString &path)
   {
      ReadEvents();
      SetPaused(true);
      if (!mAppliedCrop.empty()) {
         mApi.Check(mApi.setPropertyString(mHandle.get(), "video-crop", ""),
            "Clearing the previous picture crop");
      }
      mAppliedCrop.clear();
      mLoaded = false; mRequestedPath = path;
#ifndef _WIN32
      mPicture = wxNullBitmap;
      {
         std::lock_guard lock{mFrameMutex};
         ++mRenderGeneration;
         mRenderedPixels.clear();
      }
      mSurface->Refresh(false);
#endif
      const auto filename = Utf8(path);
      const char *arguments[]{"loadfile", filename.c_str(), "replace", nullptr};
      mApi.Check(mApi.command(mHandle.get(), arguments), "Opening video");
   }

   VideoPreview::PlayerSnapshot ReadState()
   {
      ReadEvents();
#ifndef _WIN32
      const auto size = mSurface->GetClientSize();
      const int width = std::max(1, size.x), height = std::max(1, size.y);
      bool framePending;
      {
         std::lock_guard lock{mFrameMutex};
         if (mRenderError)
            std::rethrow_exception(mRenderError);
         if (width != mRenderWidth || height != mRenderHeight) {
            mRenderWidth = width;
            mRenderHeight = height;
            ++mRenderGeneration;
            mRenderedPixels.clear();
         }
         framePending = !mRenderedPixels.empty();
      }
      if (framePending)
         mSurface->Refresh(false);
#endif
      VideoPreview::PlayerSnapshot result;
      if (!mLoaded)
         return result;
      if (!ApplyCrop()) return result;
      const auto position = Number("time-pos");
      const auto duration = Number("duration");
      if (!position || !duration)
         return result;
      result.ready = true;
      result.paused = Flag("pause");
      result.seeking = Flag("seeking");
      result.position = *position;
      result.duration = *duration;
      result.frameRate = Number("container-fps").value_or(30.0);
      result.speed = Number("speed").value_or(1.0);
      return result;
   }

   bool HasAudio()
   {
      // Audio output is disabled in mpv, so query the stream list rather than
      // the selected audio ID. Silent videos are still valid references.
      int64_t count{};
      mApi.Check(mApi.get(mHandle.get(), "track-list/count", MPV_FORMAT_INT64,
         &count), "Reading video streams");
      for (int64_t i = 0; i < count; ++i) {
         const auto property = "track-list/" + std::to_string(i) + "/type";
         char *type{};
         mApi.Check(mApi.get(mHandle.get(), property.c_str(), MPV_FORMAT_STRING,
            &type), "Reading stream type");
         const std::unique_ptr<char, decltype(&mpv_free)> value{ type, mApi.free };
         if (value && std::string{ value.get() } == "audio")
            return true;
      }
      return false;
   }

   void SetCrop(const VideoEditing::VideoFrameCrop &crop)
   {
      VideoEditing::RequireUsableVideoFrameCrop(crop);
      mCrop = crop;
      ApplyCrop();
   }

   double Property(const char *name) { return Number(name).value_or(0.0); }

   void SetPaused(bool value)
   {
      int paused = value;
      mApi.Check(mApi.set(mHandle.get(), "pause", MPV_FORMAT_FLAG, &paused),
         "Pausing/resuming video");
   }

   void SetSpeed(double value)
   {
      mApi.Check(mApi.set(mHandle.get(), "speed", MPV_FORMAT_DOUBLE, &value),
         "Setting video speed");
   }

   void Seek(double position)
   {
      std::ostringstream number;
      number.imbue(std::locale::classic());
      number << std::setprecision(17) << position;
      const auto text = number.str();
      const char *arguments[]{ "seek", text.c_str(), "absolute+exact", nullptr };
      mApi.Check(mApi.command(mHandle.get(), arguments), "Seeking video");
   }
};

VideoMediaPlayer::VideoMediaPlayer(wxWindow &surface, const wxString &path)
   : mImpl(std::make_unique<Impl>(surface, path)) {}
VideoMediaPlayer::~VideoMediaPlayer()
{
#ifndef _WIN32
   mImpl->mSurface->Unbind(wxEVT_PAINT, &Impl::PaintLinuxVideoFrame, mImpl.get());
#endif
}
void VideoMediaPlayer::OpenVideoFile(const wxString &path) { mImpl->OpenFile(path); }
PlayerSnapshot VideoMediaPlayer::ReadPlaybackState() { return mImpl->ReadState(); }
bool VideoMediaPlayer::HasAudioStream() { return mImpl->HasAudio(); }
double VideoMediaPlayer::ReadNumericVideoProperty(const char *name) { return mImpl->Property(name); }
void VideoMediaPlayer::SetPlaybackPaused(bool paused) { mImpl->SetPaused(paused); }
void VideoMediaPlayer::SetPlaybackSpeed(double speed) { mImpl->SetSpeed(speed); }
void VideoMediaPlayer::SeekSourceTime(double position) { mImpl->Seek(position); }
void VideoMediaPlayer::SetPictureCrop(const VideoEditing::VideoFrameCrop &crop) { mImpl->SetCrop(crop); }
}
