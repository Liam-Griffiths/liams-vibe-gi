/**
 * main.cpp - Vibe-GI Renderer Entry Point
 * 
 * This is the main entry point for the vibe-gi renderer, implementing a sophisticated
 * real-time global illumination system using radiance cascades. The renderer features:
 * 
 * - Radiance Cascades GI: Multi-scale indirect lighting computation
 * - Deferred Rendering: G-buffer based lighting pipeline
 * - Temporal Anti-Aliasing (TAA): Motion-based temporal upsampling
 * - Screen Space Ambient Occlusion (SSAO): Real-time ambient occlusion
 * - PBR Materials: Physically based material system
 * - Shadow Mapping: Directional light shadow casting
 * 
 * The rendering pipeline follows these main passes:
 * 1. Shadow Map Generation
 * 2. G-Buffer Pass (geometry data)
 * 3. SSAO Computation
 * 4. Radiance Cascades GI
 * 5. Final Composite
 * 6. Temporal Anti-Aliasing
 * 
 * Controls:
 * - WASD: Camera movement
 * - Mouse: Look around
 * - 1-8: Scene selection (Cornell Box, Teapot, Stone Floor, Shadow Test, Default, Sponza, glTF Sponza, Chess)
 * - Arrow Keys: Move light
 * - K/L: Light height
 * - O/P: Light intensity
 * - I/U: Light radius
 * - M: Toggle ambient lighting
 * - V: Toggle main light on/off
 * - G: Toggle global illumination
 * - T: Toggle SSAO
 * - F: Toggle screen space reflections
 * - C: Cycle anti-aliasing (None/FXAA/TAA)
 * - Z: Cycle quality levels
 * - J: Toggle frustum culling
 * - R: Reset temporal accumulation
 * - X: Show performance breakdown
 * - Space: Pause/unpause
 * - ESC: Exit
 */

#include <iostream>
#include <vector>
#include <memory>
#include <thread>
#include <mutex>
#include <atomic>
#include <queue>
#include <future>
#include <unordered_map>
#include <chrono>
#include <cfloat>
#include <iomanip>

// Core rendering components
#include "../include/Window.h"
#include "../include/Camera.h"
#include "../include/Shader.h"
#include "../include/Mesh.h"

// Entity-Component-System architecture
#include "../include/Entity.h"
#include "../include/TransformComponent.h"
#include "../include/MeshComponent.h"
#include "../include/MaterialComponent.h"
#include "../include/LightComponent.h"
#include "../include/Scene.h"
#include "../scripts/Behaviour.h"
#include "../scripts/RotationComponent.h"

// Advanced rendering features
#include "../include/ShadowMap.h"
#include "../include/FullscreenQuad.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "RadianceCascades.h"
#include "ScreenPasses.h"

#include <string>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include "../include/GLHeaders.h"
#include <algorithm>

// Build information
#define BUILD_NUMBER "24001"
#define BUILD_DATE __DATE__

// Enhanced performance profiler with detailed logging
class PerformanceProfiler {
private:
    struct TimingData {
        std::chrono::time_point<std::chrono::high_resolution_clock> start;
        float lastTime = 0.0f;
        float minTime = FLT_MAX;
        float maxTime = 0.0f;
        float avgTime = 0.0f;
        int sampleCount = 0;
        
        void updateStats(float newTime) {
            lastTime = newTime;
            minTime = std::min(minTime, newTime);
            maxTime = std::max(maxTime, newTime);
            
            // Rolling average
            sampleCount++;
            float alpha = std::min(1.0f / sampleCount, 0.1f); // Converge to 10-sample average
            avgTime = avgTime * (1.0f - alpha) + newTime * alpha;
        }
    };
    
    std::unordered_map<std::string, TimingData> cpuTimers;
    std::mutex timerMutex;
    int frameCounter = 0;
    std::chrono::time_point<std::chrono::high_resolution_clock> frameStart;
    
public:
    void beginFrame() {
        frameStart = std::chrono::high_resolution_clock::now();
        frameCounter++;
    }
    
    void beginTimer(const std::string& name) {
        std::lock_guard<std::mutex> lock(timerMutex);
        cpuTimers[name].start = std::chrono::high_resolution_clock::now();
    }
    
    void endTimer(const std::string& name) {
        auto end = std::chrono::high_resolution_clock::now();
        std::lock_guard<std::mutex> lock(timerMutex);
        
        auto& timer = cpuTimers[name];
        float elapsed = std::chrono::duration<float, std::milli>(end - timer.start).count();
        timer.updateStats(elapsed);
    }
    
    void logDetailedStats() {
        std::lock_guard<std::mutex> lock(timerMutex);
        
        std::cout << "\n=== PERFORMANCE BREAKDOWN (Frame " << frameCounter << ") ===" << std::endl;
        std::cout << std::fixed << std::setprecision(2);
        
        // Sort by average time (highest first)
        std::vector<std::pair<std::string, TimingData*>> sortedTimers;
        for (auto& [name, data] : cpuTimers) {
            sortedTimers.push_back({name, &data});
        }
        std::sort(sortedTimers.begin(), sortedTimers.end(), 
            [](const auto& a, const auto& b) { return a.second->avgTime > b.second->avgTime; });
        
        float totalTime = 0.0f;
        for (const auto& [name, data] : sortedTimers) {
            totalTime += data->avgTime;
        }
        
        for (const auto& [name, data] : sortedTimers) {
            float percentage = (data->avgTime / totalTime) * 100.0f;
            std::cout << std::setw(20) << name << ": " 
                     << std::setw(6) << data->avgTime << "ms avg (" 
                     << std::setw(5) << percentage << "%) [" 
                     << std::setw(6) << data->minTime << " - " 
                     << std::setw(6) << data->maxTime << "ms]" << std::endl;
        }
        
        auto frameEnd = std::chrono::high_resolution_clock::now();
        float frameTime = std::chrono::duration<float, std::milli>(frameEnd - frameStart).count();
        std::cout << std::setw(20) << "TOTAL_FRAME" << ": " 
                 << std::setw(6) << frameTime << "ms" << std::endl;
        std::cout << std::setw(20) << "TARGET_60FPS" << ": " 
                 << std::setw(6) << "16.67ms (current: " << (1000.0f / frameTime) << " fps)" << std::endl;
        std::cout << "========================================\n" << std::endl;
    }
    
    float getLastTime(const std::string& name) {
        std::lock_guard<std::mutex> lock(timerMutex);
        auto it = cpuTimers.find(name);
        return (it != cpuTimers.end()) ? it->second.lastTime : 0.0f;
    }
};

// Input processing thread data
struct InputData {
    std::atomic<bool> moveForward{false};
    std::atomic<bool> moveBackward{false};
    std::atomic<bool> moveLeft{false};
    std::atomic<bool> moveRight{false};
    std::atomic<bool> ambientToggle{false};
    std::atomic<bool> giToggle{false};
    std::atomic<bool> ssaoToggle{false};
    std::atomic<bool> lightToggle{false};      // V key - toggle main light
    std::atomic<bool> qualityToggle{false};
    std::atomic<bool> resetTemporal{false};
    std::atomic<bool> pauseToggle{false};
    std::atomic<bool> exitRequested{false};
    std::atomic<bool> ssrToggle{false};        // F key - toggle SSR
    std::atomic<bool> antiAliasingToggle{false}; // C key - cycle AA modes
    std::atomic<bool> showPerformance{false};  // X key - show performance breakdown
    std::atomic<bool> cullingToggle{false};    // J key - toggle frustum culling
    std::atomic<bool> hudToggle{false};
    std::atomic<bool> indirectToggle{false};   // / key - inspect indirect lighting
    
    // Scene selection (1-8 keys)
    std::atomic<int> sceneSelection{-1};       // -1 = no selection, 0-7 = scene index
    
    // Light controls
    std::atomic<float> lightMoveX{0.0f};
    std::atomic<float> lightMoveZ{0.0f};
    std::atomic<float> lightMoveY{0.0f};
    std::atomic<float> lightIntensityDelta{0.0f};
    std::atomic<float> lightRadiusDelta{0.0f};
    
    std::mutex mouseMutex;
    double mouseX = 0.0, mouseY = 0.0;
    bool mouseUpdated = false;
};



// Function prototypes
void framebuffer_size_callback(GLFWwindow* window, int width, int height);
void mouse_callback(GLFWwindow* window, double xpos, double ypos);
void window_focus_callback(GLFWwindow* window, int focused);

// Desired mouse-capture state. On Wayland, GLFW_CURSOR_DISABLED only engages once the
// window has pointer focus, so the actual cursor mode is (re)asserted from this flag in
// window_focus_callback whenever focus arrives (e.g. on startup click / alt-tab back).
std::atomic<bool> g_cursorCaptured{true};

// Multithreading function prototypes
void inputProcessingThread(GLFWwindow* window, InputData& inputData, std::atomic<bool>& running);

// Global variables for mouse input handling
bool firstMouse = true;
float lastX = 1280.0f / 2.0;
float lastY = 800.0f / 2.0;

// Asynchronous input processing thread function
void inputProcessingThread(GLFWwindow* window, InputData& inputData, std::atomic<bool>& running) {
    while (running) {
        // Reset movement states each frame
        inputData.moveForward = glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS;
        inputData.moveBackward = glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS;
        inputData.moveLeft = glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS;
        inputData.moveRight = glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS;
        inputData.exitRequested = glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS;
        
        // Light movement controls - accumulate over time
        float lightSpeed = 0.05f; // Reduced for smoother control
        inputData.lightMoveX = 0.0f;
        inputData.lightMoveZ = 0.0f;
        inputData.lightMoveY = 0.0f;
        inputData.lightIntensityDelta = 0.0f;
        inputData.lightRadiusDelta = 0.0f;
        
        if (glfwGetKey(window, GLFW_KEY_LEFT) == GLFW_PRESS) inputData.lightMoveX = -lightSpeed;
        if (glfwGetKey(window, GLFW_KEY_RIGHT) == GLFW_PRESS) inputData.lightMoveX = lightSpeed;
        if (glfwGetKey(window, GLFW_KEY_UP) == GLFW_PRESS) inputData.lightMoveZ = -lightSpeed;
        if (glfwGetKey(window, GLFW_KEY_DOWN) == GLFW_PRESS) inputData.lightMoveZ = lightSpeed;
        if (glfwGetKey(window, GLFW_KEY_K) == GLFW_PRESS) inputData.lightMoveY = lightSpeed;
        if (glfwGetKey(window, GLFW_KEY_L) == GLFW_PRESS) inputData.lightMoveY = -lightSpeed;
        if (glfwGetKey(window, GLFW_KEY_O) == GLFW_PRESS) inputData.lightIntensityDelta = lightSpeed;
        if (glfwGetKey(window, GLFW_KEY_P) == GLFW_PRESS) inputData.lightIntensityDelta = -lightSpeed;
        if (glfwGetKey(window, GLFW_KEY_I) == GLFW_PRESS) inputData.lightRadiusDelta = lightSpeed;
        if (glfwGetKey(window, GLFW_KEY_U) == GLFW_PRESS) inputData.lightRadiusDelta = -lightSpeed;
        
        // Toggle states (handled with static debouncing)
        static bool lastM = false, lastG = false, lastT = false, lastV = false, lastZ = false, lastR = false, lastSpace = false, lastF = false, lastC = false, lastX = false, lastJ = false;
        static bool sceneHeld[8] = {};
        
        bool currentM = glfwGetKey(window, GLFW_KEY_M) == GLFW_PRESS;
        if (!lastM && currentM) inputData.ambientToggle = true;
        lastM = currentM;
        
        bool currentG = glfwGetKey(window, GLFW_KEY_G) == GLFW_PRESS;
        if (!lastG && currentG) inputData.giToggle = true;
        lastG = currentG;
        
        bool currentT = glfwGetKey(window, GLFW_KEY_T) == GLFW_PRESS;
        if (!lastT && currentT) inputData.ssaoToggle = true;
        lastT = currentT;
        
        bool currentV = glfwGetKey(window, GLFW_KEY_V) == GLFW_PRESS;
        if (!lastV && currentV) inputData.lightToggle = true;
        lastV = currentV;
        
        bool currentZ = glfwGetKey(window, GLFW_KEY_Z) == GLFW_PRESS;
        if (!lastZ && currentZ) inputData.qualityToggle = true;
        lastZ = currentZ;
        
        bool currentR = glfwGetKey(window, GLFW_KEY_R) == GLFW_PRESS;
        if (!lastR && currentR) inputData.resetTemporal = true;
        lastR = currentR;
        
        bool currentSpace = glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_PRESS;
        if (!lastSpace && currentSpace) inputData.pauseToggle = true;
        lastSpace = currentSpace;
        
        bool currentF = glfwGetKey(window, GLFW_KEY_F) == GLFW_PRESS;
        if (!lastF && currentF) inputData.ssrToggle = true;
        lastF = currentF;
        
        bool currentC = glfwGetKey(window, GLFW_KEY_C) == GLFW_PRESS;
        if (!lastC && currentC) inputData.antiAliasingToggle = true;
        lastC = currentC;
        
        bool currentX = glfwGetKey(window, GLFW_KEY_X) == GLFW_PRESS;
        static bool lastH = false;
        bool currentH = glfwGetKey(window, GLFW_KEY_H) == GLFW_PRESS;
        if (currentH && !lastH) inputData.hudToggle = true;
        lastH = currentH;
        bool currentQuestion = glfwGetKey(window, GLFW_KEY_SLASH) == GLFW_PRESS; // '?' is usually shift + '/'
        if (!lastX && currentX) inputData.showPerformance = true;
        static bool lastQuestion = false;
        if (!lastQuestion && currentQuestion) inputData.indirectToggle = true;
        lastQuestion = currentQuestion;
        lastX = currentX;
        
        bool currentJ = glfwGetKey(window, GLFW_KEY_J) == GLFW_PRESS;
        if (!lastJ && currentJ) inputData.cullingToggle = true;
        lastJ = currentJ;
        
        for (int i = 0; i < 8; ++i) {
            bool down = glfwGetKey(window, GLFW_KEY_1 + i) == GLFW_PRESS;
            if (down && !sceneHeld[i]) inputData.sceneSelection = i;
            sceneHeld[i] = down;
        }

        // Run at 120 Hz for responsive input
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
}



/**
 * Main rendering loop and application entry point
 * 
 * Initializes the rendering system, sets up the complete graphics pipeline,
 * and runs the main game loop with real-time global illumination.
 */
int main() {
    // Multithreading setup (declared outside try block for proper cleanup)
    InputData inputData;
    std::atomic<bool> inputThreadRunning{false};
    std::thread inputThread;
    
    try {
        // Initialize main window with OpenGL context
        Window window(1280, 800, "Vibe-GI: Global Illumination Renderer");

        // Set up window callbacks for input handling
        glfwSetFramebufferSizeCallback(window.getGLFWWindow(), framebuffer_size_callback);
        glfwSetInputMode(window.getGLFWWindow(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);
        glfwSetCursorPosCallback(window.getGLFWWindow(), mouse_callback);
        glfwSetWindowFocusCallback(window.getGLFWWindow(), window_focus_callback);
        glfwFocusWindow(window.getGLFWWindow()); // ensure focus so cursor capture engages immediately

        // Enable depth testing for proper 3D rendering
        glEnable(GL_DEPTH_TEST);
        
        // Disable vsync for maximum performance
        glfwSwapInterval(0);

        // Initialize all shaders for the rendering pipeline
        Shader shadowShader("shaders/shadow_depth.vert", "shaders/shadow_depth.frag");     // Shadow map generation
        Shader gBufferShader("shaders/gbuffer.vert", "shaders/gbuffer.frag");             // Deferred geometry pass
        Shader compositeShader("shaders/fullscreen.vert", "shaders/final_composite.frag"); // Final lighting composite
        Shader transparentShader("shaders/transparent.vert", "shaders/transparent.frag"); // Forward refraction pass (glass)
        Shader copyShader("shaders/fullscreen.vert", "shaders/copy.frag");               // Direct copy (no AA)
        Shader ssaoShader("shaders/fullscreen.vert", "shaders/ssao.frag");                // Screen-space ambient occlusion
        Shader ssaoBlurShader("shaders/fullscreen.vert", "shaders/ssao_blur.frag");       // SSAO blur for noise reduction
        Shader ssrShader("shaders/fullscreen.vert", "shaders/ssr.frag");                  // Screen-space reflections
        Shader taaShader("shaders/fullscreen.vert", "shaders/taa.frag");                  // Temporal anti-aliasing
        Shader fxaaShader("shaders/fullscreen.vert", "shaders/fxaa.frag");                // Fast approximate anti-aliasing
        // Initialize ImGui for ultra-fast UI rendering
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO(); (void)io;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        
        // Setup ImGui style
        ImGui::StyleColorsDark();
        
        // Setup Platform/Renderer backends
        ImGui_ImplGlfw_InitForOpenGL(window.getGLFWWindow(), true);
        ImGui_ImplOpenGL3_Init("#version 330");

        // Initialize core rendering systems
        ShadowMap shadowMap;                                    // Directional light shadow mapping
        ScreenPasses screen(1280, 800);
        RadianceCascades gi;
        FullscreenQuad quad;                                    // Fullscreen quad for post-processing

        // Create offscreen framebuffer for composite pass (before TAA)
        // This allows us to apply temporal anti-aliasing as a final step
        unsigned int compositeFBO;
        unsigned int compositeTexture;
        glGenFramebuffers(1, &compositeFBO);
        glGenTextures(1, &compositeTexture);
        glBindTexture(GL_TEXTURE_2D, compositeTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1280, 800, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glBindFramebuffer(GL_FRAMEBUFFER, compositeFBO);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, compositeTexture, 0);
        // Depth attachment so the forward transparent (glass) pass can depth-sort itself
        // against other glass. Opaque occlusion is handled separately in the shader.
        unsigned int compositeDepthRBO;
        glGenRenderbuffers(1, &compositeDepthRBO);
        glBindRenderbuffer(GL_RENDERBUFFER, compositeDepthRBO);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 1280, 800);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, compositeDepthRBO);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            std::cerr << "Composite FBO incomplete!" << std::endl;
        }

        // Background copy target: the opaque composite is copied here so the transparent
        // pass can sample it for refraction without reading the framebuffer it draws into.
        unsigned int backgroundFBO, backgroundTexture;
        glGenFramebuffers(1, &backgroundFBO);
        glGenTextures(1, &backgroundTexture);
        glBindTexture(GL_TEXTURE_2D, backgroundTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1280, 800, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, backgroundFBO);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, backgroundTexture, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            std::cerr << "Background FBO incomplete!" << std::endl;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);

        // Create scene with ECS architecture
        Scene scene;

        // Set up camera for mouse input
        glfwSetWindowUserPointer(window.getGLFWWindow(), &scene.camera);

        // Timing and performance tracking variables
        // Main rendering settings and toggles
        bool ambientEnabled = false;    // Toggle for ambient lighting (default off)
        float ambientStrength = 0.08f;  // Ambient light intensity (GUI slider; applied when enabled)
        bool giEnabled = true;          // Toggle for global illumination (default on)
        bool ssaoEnabled = false;       // Toggle for screen space ambient occlusion (default off)
        bool ssrEnabled = false;        // Toggle for screen space reflections (default off)
        bool lightEnabled = true;       // Toggle for main light (default on)
        bool skyboxEnabled = true;      // Procedural sky behind the scene (open scenes like Sponza)
        float giStrengthScale = 1.0f;   // User multiplier on GI strength (lower lets material/normal detail show)
        bool indirectOnly = false;
        bool showControls = true;
        bool paused = false;            // Toggle for pause state
        float pausedTime = 0.0f;        // Time accumulator for pause system
        int antiAliasingMode = 2;       // AA mode: 0=none, 1=FXAA, 2=TAA (default TAA)
        int qualityLevel = 2;           // Quality level: 0=super low, 1=performance, 2=balanced, 3=high, 4=ultra (default: Balanced)
        bool cullingEnabled = false;    // Leave frustum culling off by default (avoid false negatives)

        // Camera / shadow quality controls (GUI-driven)
        float cameraFov = 45.0f;        // Vertical field of view in degrees
        float shadowBias = 0.0006f;     // Slope-scaled shadow depth bias (kills streaky acne)
        float shadowSoftnessScale = 1.0f; // PCF radius multiplier (softens jagged edges)
        float shadowCoverage = 18.0f;   // Shadow frustum half-size in world units (smaller = crisper)
        float refractScale = 0.5f;      // Strength of glass refraction distortion (forward pass)
        bool skyGiEnabled = true;       // Environment at the grid boundary
        float skyGiStrength = 0.3f;     // Incident radiance for escaping rays

        // Culling statistics
        int totalEntities = 0;          // Total entities in scene
        int culledEntities = 0;         // Entities culled this frame
        int renderedEntities = 0;       // Entities rendered this frame

        float deltaTime = 0.0f;         // Frame time delta
        float lastFrame = 0.0f;         // Previous frame timestamp
        int frameCount = 0;             // Frame counter for FPS calculation
        float fpsTimer = 0.0f;          // FPS calculation timer
        int fps = 0;                    // Current FPS
        static int lastWidth = 1280;       // Previous frame width (for resize detection)
        static int lastHeight = 800;      // Previous frame height (for resize detection)

        // Enhanced performance profiler
        PerformanceProfiler profiler;
        
        // Start input processing thread
        inputThreadRunning = true;
        inputThread = std::thread(inputProcessingThread, window.getGLFWWindow(), std::ref(inputData), std::ref(inputThreadRunning));
        
        // Performance monitoring for profiler output
        float frameTime = 0.0f;
        float shadowTime = 0.0f;
        float gbufferTime = 0.0f;
        float ssaoTime = 0.0f;
        float giTime = 0.0f;
        float compositeTime = 0.0f;

        /**
         * MAIN RENDER LOOP
         * 
         * This loop implements the complete real-time rendering pipeline with
         * global illumination, running at interactive frame rates.
         */
        while (!window.shouldClose()) {
            // Begin detailed frame profiling
            profiler.beginFrame();
            
            profiler.beginTimer("frame_setup");
            // Calculate frame timing for smooth animation and movement
            float currentFrame = glfwGetTime();
            deltaTime = currentFrame - lastFrame;
            lastFrame = currentFrame;

            // Update FPS counter
            frameCount++;
            fpsTimer += deltaTime;
            if (fpsTimer >= 1.0f) {
                fps = static_cast<int>(frameCount / fpsTimer);
                frameCount = 0;
                fpsTimer -= 1.0f;
            }
            profiler.endTimer("frame_setup");
            
            profiler.beginTimer("input_processing");
            // Process input from async thread
            if (inputData.exitRequested) {
                glfwSetWindowShouldClose(window.getGLFWWindow(), true);
            }
            
            // Handle toggle states
            if (inputData.ambientToggle.exchange(false)) {
                ambientEnabled = !ambientEnabled;
            }
            if (inputData.giToggle.exchange(false)) {
                giEnabled = !giEnabled;
                screen.resetTemporalAccumulation();
            }
            if (inputData.ssaoToggle.exchange(false)) {
                ssaoEnabled = !ssaoEnabled;
            }
            if (inputData.lightToggle.exchange(false)) {
                lightEnabled = !lightEnabled;
                // Reset temporal accumulation when light state changes
                screen.resetTemporalAccumulation();
            }
            if (inputData.ssrToggle.exchange(false)) {
                ssrEnabled = !ssrEnabled;
            }
            if (inputData.antiAliasingToggle.exchange(false)) {
                antiAliasingMode = (antiAliasingMode + 1) % 3; // Cycle: None -> FXAA -> TAA -> None
            }
            if (inputData.hudToggle.exchange(false)) showControls = !showControls;
            if (inputData.indirectToggle.exchange(false)) {
                indirectOnly = !indirectOnly;
                screen.resetTemporalAccumulation();
            }
            if (inputData.cullingToggle.exchange(false)) {
                cullingEnabled = !cullingEnabled;
            }
            if (inputData.qualityToggle.exchange(false)) {
                qualityLevel = (qualityLevel + 1) % 5; // 5 quality levels: 0-4
                screen.resetTemporalAccumulation();
            }

            if (inputData.resetTemporal.exchange(false)) {
                screen.resetTemporalAccumulation();
            }
            if (inputData.pauseToggle.exchange(false)) {
                paused = !paused;
                g_cursorCaptured = !paused;
                if (paused) {
                    pausedTime = glfwGetTime();
                    glfwSetInputMode(window.getGLFWWindow(), GLFW_CURSOR, GLFW_CURSOR_NORMAL);
                } else {
                    glfwSetInputMode(window.getGLFWWindow(), GLFW_CURSOR, GLFW_CURSOR_DISABLED);
                }
            }
            
            // Process camera movement (only when not paused).
            if (!paused) {
                if (inputData.moveForward)  { scene.camera.processKeyboard(0, deltaTime); }
                if (inputData.moveBackward) { scene.camera.processKeyboard(1, deltaTime); }
                if (inputData.moveLeft)     { scene.camera.processKeyboard(2, deltaTime); }
                if (inputData.moveRight)    { scene.camera.processKeyboard(3, deltaTime); }
            }

            // Process light controls from async input (only when not paused)
            if (!paused) {
                for (const auto& entity : scene.entities) {
                    if (auto light = entity->getComponent<LightComponent>()) {
                        if (auto transform = entity->getComponent<TransformComponent>()) {
                            // Apply light movement from async input
                            if (inputData.lightMoveX != 0.0f || inputData.lightMoveZ != 0.0f || inputData.lightMoveY != 0.0f) {
                                transform->position.x += inputData.lightMoveX * deltaTime * 60.0f; // Scale by frame rate
                                transform->position.z += inputData.lightMoveZ * deltaTime * 60.0f;
                                transform->position.y += inputData.lightMoveY * deltaTime * 60.0f;
                            }

                            // Apply light property changes
                            if (inputData.lightIntensityDelta != 0.0f) {
                                light->intensity += inputData.lightIntensityDelta * deltaTime * 60.0f;
                                light->intensity = std::max(0.0f, light->intensity);
                            }

                            if (inputData.lightRadiusDelta != 0.0f) {
                                light->radius += inputData.lightRadiusDelta * deltaTime * 60.0f;
                                light->radius = std::max(0.5f, light->radius);
                            }
                        }
                    }
                }

                // Update all behaviour components (only when not paused)
                for (const auto& entity : scene.entities) {
                    if (auto behaviour = entity->getComponent<Behaviour>()) {
                        if (!behaviour->hasStarted()) {
                            behaviour->Start();
                            behaviour->markStarted();
                        }
                        behaviour->Update(deltaTime);
                    }
                }
            }
            profiler.endTimer("input_processing");
            
            profiler.beginTimer("scene_setup");
            // Extract light information from ECS for rendering
            // In a real engine, this would support multiple lights
            glm::vec3 lightPos(0.0f);
            glm::vec3 lightColor(1.0f);
            float lightRadius = 2.0f; // Default radius for light attenuation
            static glm::vec3 lastLightPos(0.0f);
            static bool firstFrame = true;
            
            // Find the primary light in the scene
            for (const auto& entity : scene.entities) {
                if (auto light = entity->getComponent<LightComponent>()) {
                    if (auto transform = entity->getComponent<TransformComponent>()) {
                        lightPos = transform->position;
                        // Apply light toggle - when disabled, lightColor becomes (0,0,0)
                        if (lightEnabled) {
                            lightColor = light->color * light->intensity;
                        } else {
                            lightColor = glm::vec3(0.0f, 0.0f, 0.0f);
                        }
                        lightRadius = light->radius;
                    }
                }
            }
            
            // Initialize light position tracking on first frame
            if (firstFrame) {
                lastLightPos = lightPos;
                firstFrame = false;
            }
            
            // Reproject normal camera motion. Only discard history for abrupt cuts.
            static glm::vec3 lastCameraPos = scene.camera.position;
            static glm::vec3 lastCameraDirection = scene.camera.front;
            if (glm::distance(scene.camera.position, lastCameraPos) > 1.0f ||
                glm::dot(scene.camera.front, lastCameraDirection) < 0.9f) {
                screen.resetTemporalAccumulation();
            }
            lastCameraPos = scene.camera.position;
            lastCameraDirection = scene.camera.front;

            // Reset temporal accumulation if light moved significantly
            // This prevents ghosting artifacts when lighting changes rapidly
            float lightMovement = glm::length(lightPos - lastLightPos);
            if (lightMovement > 0.01f) { // Much more sensitive threshold for light movement
                screen.resetTemporalAccumulation();
                lastLightPos = lightPos;
            }

            // Calculate light space matrix for shadow mapping
            // This defines the light's view for shadow map generation
            glm::mat4 lightSpaceMatrix = shadowMap.getLightSpaceMatrix(lightPos, lightRadius, shadowCoverage);

            // Handle window resizing - only update resources when size actually changes
            int width, height;
            glfwGetFramebufferSize(window.getGLFWWindow(), &width, &height);
            if (width != lastWidth || height != lastHeight) {
                if (width < 4 || height < 4) {
                    glfwWaitEventsTimeout(0.05);
                    continue;
                }
                screen.resize(width, height);
                for (auto texture : {compositeTexture, backgroundTexture}) {
                    glBindTexture(GL_TEXTURE_2D, texture);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
                }
                glBindRenderbuffer(GL_RENDERBUFFER, compositeDepthRBO);
                glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
                lastWidth = width;
                lastHeight = height;
                glViewport(0, 0, width, height);
            }

            // Update camera matrices with correct aspect ratio
            float aspectRatio = (float)width / (float)height;
            glm::mat4 projection = glm::perspective(glm::radians(cameraFov), aspectRatio, 0.1f, 100.0f);
            glm::mat4 view = scene.camera.getViewMatrix();

            // Update camera frustum for culling (only when culling is enabled)
            if (cullingEnabled) {
                scene.camera.updateFrustum(projection);
            }

            // Camera history for TAA
            static glm::mat4 previousView = view;
            static glm::mat4 previousProjection = projection;

            // Poll window events (input, resize, etc.)
            window.pollEvents();
            profiler.endTimer("scene_setup");

            /**
             * RENDERING PIPELINE - Multi-pass deferred rendering with global illumination
             */

            profiler.beginTimer("rendering_pipeline");
            auto passStart = std::chrono::high_resolution_clock::now();

            // PASS 1: SHADOW MAP GENERATION
            // Render scene from light's perspective to generate shadow map
            profiler.beginTimer("shadow_total");
            shadowMap.update(scene, shadowShader, lightSpaceMatrix);
            profiler.endTimer("shadow_total");
            
            shadowTime = profiler.getLastTime("shadow_total");

            // PASS 2: G-BUFFER GENERATION (Deferred Rendering)
            // Render geometry data (position, normal, albedo, motion vectors) to textures
            profiler.beginTimer("gbuffer_total");
            profiler.beginTimer("gbuffer_setup");
            
            screen.bindGBufferForWriting();
            gBufferShader.use();
            gBufferShader.setMat4("projection", projection);
            gBufferShader.setMat4("view", view);
            gBufferShader.setMat4("previousProjection", previousProjection);
            gBufferShader.setMat4("previousView", previousView);
            glViewport(0, 0, width, height);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            profiler.endTimer("gbuffer_setup");

            // Render all scene geometry to G-buffer with optional frustum culling
            profiler.beginTimer("gbuffer_render");
            totalEntities = static_cast<int>(scene.entities.size());
            culledEntities = 0;
            renderedEntities = 0;

            // Transparent entities are deferred to a forward refraction pass (deferred
            // shading can't represent see-through surfaces in the G-buffer).
            std::vector<Entity*> transparentEntities;

            for (const auto& entity : scene.entities) {
                auto meshComp = entity->getComponent<MeshComponent>();
                auto transformComp = entity->getComponent<TransformComponent>();
                auto materialComp = entity->getComponent<MaterialComponent>();

                if (materialComp && materialComp->material && materialComp->material->isTransparent()) {
                    transparentEntities.push_back(entity.get());
                    continue; // drawn later in the forward transparent pass
                }

                if (meshComp && transformComp && meshComp->mesh) {
                    // Frustum culling check (if enabled). Uses the MESH's bounding sphere
                    // transformed into world space - the entity transform alone is wrong for
                    // baked-transform geometry (e.g. glTF, where every entity sits at origin).
                    bool shouldRender = true;
                    if (cullingEnabled) {
                        glm::mat4 M = transformComp->getModelMatrix();
                        glm::vec3 center = glm::vec3(M * glm::vec4(meshComp->mesh->boundsCenter, 1.0f));
                        float maxScale = std::max({ glm::length(glm::vec3(M[0])),
                                                    glm::length(glm::vec3(M[1])),
                                                    glm::length(glm::vec3(M[2])) });
                        float radius = meshComp->mesh->boundsRadius * maxScale + 0.5f; // small margin

                        shouldRender = scene.camera.isSphereInFrustum(center, radius);
                        if (!shouldRender) {
                            culledEntities++;
                            continue; // Skip rendering this entity
                        }
                    }
                    
                    renderedEntities++;
                    
                    gBufferShader.setMat4("model", transformComp->getModelMatrix());
                    gBufferShader.setVec3("objectColor", meshComp->color);
                    
                    // Apply PBR material properties if available
                    if (materialComp && materialComp->material) {
                        materialComp->material->setUniforms(gBufferShader.ID);
                        materialComp->material->bindTextures();
                    } else {
                        // Set default material parameters when no material is present
                        gBufferShader.setBool("hasMaterial", false);
                    }
                    
                    meshComp->mesh->Draw(gBufferShader.ID);
                    
                    // Clean up texture bindings
                    if (materialComp && materialComp->material) {
                        materialComp->material->unbindTextures();
                    }
                } else {
                    // Count non-renderable entities as culled if they don't have required components
                    culledEntities++;
                }
            }
            profiler.endTimer("gbuffer_render");
            profiler.endTimer("gbuffer_total");
            
            gbufferTime = profiler.getLastTime("gbuffer_total");
            
            // PASS 3: SCREEN SPACE AMBIENT OCCLUSION (SSAO)
            // Compute ambient occlusion for enhanced depth perception (if enabled)
            // Quality-dependent SSAO: disabled for super low, enabled for others
            profiler.beginTimer("ssao_total");
            
            if (ssaoEnabled && qualityLevel > 0) {
                profiler.beginTimer("ssao_compute");
                screen.computeSSAO(ssaoShader, projection);
                profiler.endTimer("ssao_compute");
                
                // PASS 4: SSAO BLUR
                // Quality-dependent blur: skip for performance level, full for others
                profiler.beginTimer("ssao_blur");
                if (qualityLevel > 1) {
                    screen.blurSSAO(ssaoBlurShader);
                }
                profiler.endTimer("ssao_blur");
            }
            profiler.endTimer("ssao_total");
            
            ssaoTime = profiler.getLastTime("ssao_total");
            
            // PASS 5: WORLD-SPACE RADIANCE CASCADES
            profiler.beginTimer("gi_total");
            if (giEnabled) {
                gi.update(scene, qualityLevel, lightPos, lightColor, lightRadius,
                          skyGiEnabled ? skyGiStrength : 0.0f, lightSpaceMatrix, shadowMap.depthMap);
            }
            profiler.endTimer("gi_total");
            
            giTime = profiler.getLastTime("gi_total");
            
            // PASS 6: FINAL COMPOSITE TO OFFSCREEN BUFFER
            // Combine all lighting contributions into final image
            profiler.beginTimer("composite_total");
            profiler.beginTimer("composite_setup");
            
            glBindFramebuffer(GL_FRAMEBUFFER, compositeFBO);
            glViewport(0, 0, width, height);

            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glDisable(GL_DEPTH_TEST);
            
            compositeShader.use();
            compositeShader.setMat4("view", view);
            compositeShader.setMat4("lightSpaceMatrix", lightSpaceMatrix);
            compositeShader.setMat4("invView", glm::inverse(view));
            compositeShader.setMat4("invProjection", glm::inverse(projection));
            compositeShader.setBool("enableSkybox", skyboxEnabled);
            compositeShader.setVec3("lightPos", lightPos);
            compositeShader.setVec3("lightColor", lightColor);
            compositeShader.setVec3("viewPos", scene.camera.position);
            compositeShader.setFloat("lightRadius", lightRadius);
            compositeShader.setFloat("shadowBias", shadowBias);
            compositeShader.setFloat("shadowSoftnessScale", shadowSoftnessScale);
            gi.bind(compositeShader, giEnabled ? giStrengthScale : 0.0f);
            compositeShader.setBool("indirectOnly", indirectOnly);
            compositeShader.setFloat("ambientStrength", ambientEnabled ? ambientStrength : 0.0f); // GUI-controlled ambient
            compositeShader.setFloat("ssaoStrength", (ssaoEnabled && qualityLevel > 0) ? 1.0f : 0.0f); // Conditional SSAO contribution


            // Bind all G-buffer textures for lighting calculations
            compositeShader.setInt("gPosition", 0);
            compositeShader.setInt("gNormal", 1);
            compositeShader.setInt("gAlbedo", 2);
            compositeShader.setInt("gEmission", 11); // New: emission texture
            compositeShader.setInt("gMetallic", 12); // Metallic channel for PBR F0
            compositeShader.setInt("shadowMap", 3);
            compositeShader.setInt("ssaoTexture", 10);

            profiler.endTimer("composite_setup");
            
            // Activate and bind all required textures
            profiler.beginTimer("composite_textures");
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, screen.getGPosition());
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, screen.getGNormal());
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, screen.getGAlbedo());
            glActiveTexture(GL_TEXTURE3);
            glBindTexture(GL_TEXTURE_2D, shadowMap.depthMap);
            
            // Bind SSAO texture
            glActiveTexture(GL_TEXTURE10);
            glBindTexture(GL_TEXTURE_2D, qualityLevel > 1 ? screen.getSSAOBlurTexture() : screen.getSSAOTexture());
            
            // Bind emission texture
            glActiveTexture(GL_TEXTURE11);
            glBindTexture(GL_TEXTURE_2D, screen.getGEmission());

            // Bind metallic texture (PBR F0 derivation in the composite)
            glActiveTexture(GL_TEXTURE12);
            glBindTexture(GL_TEXTURE_2D, screen.getGMetallic());
            
            profiler.endTimer("composite_textures");

            // Render fullscreen quad to perform lighting calculations
            profiler.beginTimer("composite_render");
            quad.render();
            profiler.endTimer("composite_render");
            profiler.endTimer("composite_total");
            
            compositeTime = profiler.getLastTime("composite_total");
            
            glEnable(GL_DEPTH_TEST);

            // PASS 7: SCREEN SPACE REFLECTIONS (Optional)
            if (ssrEnabled && !indirectOnly) {
                profiler.beginTimer("ssr_total");
                // Trace reflections (ssr.frag outputs premultiplied reflection.rgb, a=strength).
                screen.computeSSR(ssrShader, compositeTexture, view, projection, scene.camera.position);
                // Composite the premultiplied reflection over the opaque scene.
                glBindFramebuffer(GL_FRAMEBUFFER, compositeFBO);
                glViewport(0, 0, width, height);
                glDisable(GL_DEPTH_TEST);
                glEnable(GL_BLEND);
                glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                copyShader.use();
                copyShader.setInt("inputTexture", 0);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, screen.getSSRTexture());
                quad.render();
                glDisable(GL_BLEND);
                glEnable(GL_DEPTH_TEST);
                profiler.endTimer("ssr_total");
            }

            // PASS 8: FORWARD TRANSPARENT / REFRACTION (glass pieces, e.g. A Beautiful Game).
            // Deferred shading can't store see-through surfaces, so transparent materials are
            // drawn here, after the opaque scene, sampling it for screen-space refraction.
            if (!transparentEntities.empty() && !indirectOnly) {
                profiler.beginTimer("transparent_total");

                // Snapshot the opaque composite so glass can sample it while we draw into composite.
                glBindFramebuffer(GL_FRAMEBUFFER, backgroundFBO);
                glViewport(0, 0, width, height);
                glDisable(GL_DEPTH_TEST);
                copyShader.use();
                copyShader.setInt("inputTexture", 0);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, compositeTexture);
                quad.render();

                // Draw glass into the composite FBO. Depth (cleared) sorts glass-vs-glass;
                // opaque occlusion is done per-fragment in the shader against gPosition.
                glBindFramebuffer(GL_FRAMEBUFFER, compositeFBO);
                glViewport(0, 0, width, height);
                glClear(GL_DEPTH_BUFFER_BIT);
                glEnable(GL_DEPTH_TEST);
                glDepthMask(GL_TRUE);
                glDisable(GL_BLEND);

                transparentShader.use();
                transparentShader.setMat4("view", view);
                transparentShader.setMat4("projection", projection);
                transparentShader.setVec3("lightPos", lightPos);
                transparentShader.setVec3("lightColor", lightColor);
                transparentShader.setVec2("invResolution", glm::vec2(1.0f / width, 1.0f / height));
                transparentShader.setFloat("refractScale", refractScale);
                transparentShader.setInt("backgroundTex", 0);
                transparentShader.setInt("gPosition", 1);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, backgroundTexture);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, screen.getGPosition());

                for (Entity* e : transparentEntities) {
                    auto meshComp = e->getComponent<MeshComponent>();
                    auto transformComp = e->getComponent<TransformComponent>();
                    auto materialComp = e->getComponent<MaterialComponent>();
                    if (!meshComp || !transformComp || !meshComp->mesh || !materialComp) continue;
                    Material* m = materialComp->material.get();
                    transparentShader.setMat4("model", transformComp->getModelMatrix());
                    transparentShader.setVec3("baseColor", m->baseColor);
                    transparentShader.setFloat("roughness", m->roughness);
                    transparentShader.setFloat("transmission", m->transmission);
                    transparentShader.setFloat("opacity", m->opacity);
                    transparentShader.setFloat("ior", m->ior);
                    meshComp->mesh->Draw(transparentShader.ID);
                }
                glDisable(GL_DEPTH_TEST);
                profiler.endTimer("transparent_total");
            }

            // PASS 9: ANTI-ALIASING (FXAA or TAA)
            unsigned int finalTexture = compositeTexture;
            static int previousAA = antiAliasingMode;
            if (previousAA != antiAliasingMode) screen.resetTemporalAccumulation();
            previousAA = antiAliasingMode;
            if (antiAliasingMode == 1) { // FXAA
                profiler.beginTimer("fxaa_total");
                screen.applyFXAA(fxaaShader, finalTexture);
                finalTexture = screen.getTAATexture(); // Reuse TAA texture for FXAA output
                profiler.endTimer("fxaa_total");
            } else if (antiAliasingMode == 2) { // TAA
                profiler.beginTimer("taa_total");
                glm::mat4 currentViewProj = projection * view;
                static glm::mat4 previousViewProj = currentViewProj;
                screen.applyTAA(taaShader, finalTexture, currentViewProj, previousViewProj);
                finalTexture = screen.getTAATexture();
                previousViewProj = currentViewProj;
                profiler.endTimer("taa_total");
            }

            // PASS 10: FINAL OUTPUT TO SCREEN
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glDisable(GL_DEPTH_TEST);

            copyShader.use();
            copyShader.setInt("inputTexture", 0);

            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, finalTexture);

            quad.render();

            glEnable(GL_DEPTH_TEST);

            // PASS 11: CONTROL PANEL (interactive ImGui widgets bound directly to state)
            profiler.beginTimer("ui_total");

            profiler.beginTimer("ui_setup");
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            profiler.endTimer("ui_setup");

            profiler.beginTimer("ui_render");
            const ImVec4 COL_ACCENT(0.4f, 0.85f, 1.0f, 1.0f);
            const ImVec4 COL_MUTED (0.6f, 0.6f, 0.6f, 1.0f);

            ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowBgAlpha(0.85f);
            if (showControls && ImGui::Begin("Vibe-GI", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            {
                // --- Stats (read-only) ---
                ImGui::TextColored(COL_ACCENT, "Vibe-GI: Real-time Global Illumination");
                ImGui::TextColored(COL_MUTED, "Build %s (%s)", BUILD_NUMBER, BUILD_DATE);
                glm::vec3 camPos = scene.camera.position;
                ImGui::Text("FPS: %d   Camera: (%.1f, %.1f, %.1f)", fps, camPos.x, camPos.y, camPos.z);

                // --- Toggles (bound directly to render state) ---
                ImGui::SeparatorText("Rendering");
                if (ImGui::Checkbox("Global Illumination", &giEnabled)) screen.resetTemporalAccumulation();
                ImGui::Checkbox("SSAO", &ssaoEnabled); ImGui::SameLine();
                ImGui::Checkbox("SSR", &ssrEnabled);
                ImGui::Checkbox("Ambient", &ambientEnabled); ImGui::SameLine();
                if (ImGui::Checkbox("Main Light", &lightEnabled)) screen.resetTemporalAccumulation();
                ImGui::BeginDisabled(!ambientEnabled);
                ImGui::SliderFloat("Ambient Strength", &ambientStrength, 0.0f, 1.0f, "%.3f");
                ImGui::EndDisabled();
                ImGui::Checkbox("Frustum Culling", &cullingEnabled); ImGui::SameLine();
                ImGui::Checkbox("Skybox", &skyboxEnabled);
                ImGui::TextColored(COL_MUTED, "Culled: %d / %d", culledEntities, totalEntities);

                // --- Light controls (edit the primary light's ECS component directly) ---
                ImGui::SeparatorText("Light");
                {
                    LightComponent* primaryLight = nullptr;
                    for (const auto& e : scene.entities) {
                        if (auto lc = e->getComponent<LightComponent>()) { primaryLight = lc; break; }
                    }
                    if (primaryLight) {
                        ImGui::ColorEdit3("Color", &primaryLight->color[0], ImGuiColorEditFlags_NoInputs);
                        ImGui::SliderFloat("Intensity", &primaryLight->intensity, 0.0f, 300.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
                        ImGui::SliderFloat("Radius", &primaryLight->radius, 0.5f, 120.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
                        ImGui::TextColored(COL_MUTED, "Presets:"); ImGui::SameLine();
                        if (ImGui::SmallButton("White"))   primaryLight->color = glm::vec3(1.0f, 1.0f, 1.0f);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Day"))     primaryLight->color = glm::vec3(1.0f, 0.95f, 0.88f);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Evening")) primaryLight->color = glm::vec3(1.0f, 0.55f, 0.30f);
                    } else {
                        ImGui::TextColored(COL_MUTED, "No light in scene");
                    }
                }

                ImGui::SeparatorText("World-space radiance cascades");
                const char* qualityNames[] = { "Low (16^3)", "Performance (24^3)",
                                               "Balanced (32^3)", "High (40^3)", "Ultra (48^3)" };
                if (ImGui::Combo("Quality", &qualityLevel, qualityNames, IM_ARRAYSIZE(qualityNames)))
                    screen.resetTemporalAccumulation();
                // Lower this if strong GI is washing out material/normal-map detail (flat look).
                ImGui::SliderFloat("GI Strength", &giStrengthScale, 0.0f, 2.0f, "%.2f");
                ImGui::Checkbox("Sky radiance", &skyGiEnabled);
                if (skyGiEnabled) {
                    ImGui::SameLine();
                    ImGui::SliderFloat("##skygifill", &skyGiStrength, 0.0f, 1.0f, "%.2f");
                }
                const char* aaNames[] = { "None", "FXAA", "TAA" };
                ImGui::Combo("Anti-Aliasing", &antiAliasingMode, aaNames, IM_ARRAYSIZE(aaNames));
                if (ImGui::Checkbox("Indirect only (/)", &indirectOnly))
                    screen.resetTemporalAccumulation();
                ImGui::Text("4 levels  |  %d^3 probes  |  build %u", gi.resolution(), gi.updates());
                if (gi.lastSolveMs() > 0.0f)
                    ImGui::Text("Last GI rebuild (GPU)  %.2f ms", gi.lastSolveMs());

                // --- Camera & shadow quality controls ---
                ImGui::SeparatorText("Camera & Shadows");
                ImGui::SliderFloat("Field of View", &cameraFov, 20.0f, 110.0f, "%.0f deg");
                // Smaller coverage = the 4096^2 shadow map covers less world space, so each
                // texel is smaller and shadows are crisper. Raise it if shadows get clipped.
                if (ImGui::SliderFloat("Shadow Coverage", &shadowCoverage, 1.0f, 40.0f, "%.1f", ImGuiSliderFlags_Logarithmic))
                    screen.resetTemporalAccumulation();
                // Raise if direct light looks streaky (self-shadow acne); lower if shadows
                // detach from contact points (peter-panning).
                ImGui::SliderFloat("Shadow Bias", &shadowBias, 0.0001f, 0.004f, "%.4f");
                // Raise to soften jagged shadow edges (wider PCF penumbra).
                ImGui::SliderFloat("Shadow Softness", &shadowSoftnessScale, 0.25f, 4.0f, "%.2f");
                // How strongly transparent/glass materials bend the scene behind them
                // (forward refraction pass, e.g. the A Beautiful Game glass pieces).
                ImGui::SliderFloat("Glass Refraction", &refractScale, 0.0f, 2.0f, "%.2f");

                // --- Scene selector (reuses the existing async load path) ---
                ImGui::SeparatorText("Scene");
                const char* sceneNames[] = { "Cornell Box", "Teapot Lightbox", "Stone Floor",
                                             "Shadow Test", "Default Lightbox", "Sponza Overhead",
                                             "Sponza (glTF PBR)", "A Beautiful Game (glTF)" };
                int sceneIdx = static_cast<int>(scene.currentScene);
                if (ImGui::Combo("Scene", &sceneIdx, sceneNames, IM_ARRAYSIZE(sceneNames)))
                    inputData.sceneSelection = sceneIdx; // handled at end of loop (loads + resets temporal)

                // --- Keyboard reference (collapsed by default) ---
                if (ImGui::CollapsingHeader("Keyboard Shortcuts")) {
                    ImGui::TextColored(COL_MUTED,
                        "WASD: move   Mouse: look   Space: pause/cursor\n"
                        "1-8: scene   G/T/F: GI/SSAO/SSR   M: ambient\n"
                        "Z: quality   C: AA   J: culling   /: indirect only\n"
                        "Arrows: move light   K/L: height   O/P: intensity   I/U: radius\n"
                        "H: hide panel   X: metrics   R: reset accumulation");
                }
            }
            if (showControls) ImGui::End();
            profiler.endTimer("ui_render");

            profiler.beginTimer("ui_cleanup");
            // Render ImGui
            ImGui::Render();
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            profiler.endTimer("ui_cleanup");
            profiler.endTimer("ui_total");
            
            float uiTime = profiler.getLastTime("ui_total");

            // Store matrices for next frame
            previousView = view;
            previousProjection = projection;

            // Present final frame to screen
            profiler.beginTimer("buffer_swap");
            window.swapBuffers();
            profiler.endTimer("buffer_swap");
            
            profiler.endTimer("rendering_pipeline");
            
            // Calculate total frame time and log detailed statistics
            auto frameEnd = std::chrono::high_resolution_clock::now();
            frameTime = std::chrono::duration<float, std::milli>(frameEnd - passStart).count();
            
            // Log detailed performance breakdown every 60 frames
            if (inputData.showPerformance.exchange(false)) { // Only log if requested
                profiler.logDetailedStats();
            }
            
            // Handle scene selection
            int selectedScene = inputData.sceneSelection.exchange(-1);
            if (selectedScene >= 0 && selectedScene <= 7) {
                scene.loadScene(static_cast<Scene::SceneType>(selectedScene));
                if (selectedScene == Scene::CORNELL_BOX) ssrEnabled = true;
                gi.invalidate();
                shadowMap.invalidate();
                // Size the shadow frustum to the scene so the map isn't wasted on empty
                // space (crisp shadows). Big architectural scene vs. tabletop vs. boxes.
                shadowCoverage = (selectedScene == Scene::GLTF_SPONZA || selectedScene == Scene::SPONZA_OVERHEAD) ? 18.0f
                               : (selectedScene == Scene::ABEAUTIFULGAME) ? 2.5f
                               : 6.0f;
                // Reset temporal accumulation when scene changes
                screen.resetTemporalAccumulation();
            }
        }

        // Clean up multithreading resources
        inputThreadRunning = false;
        inputThread.join();

        // Cleanup ImGui
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();

    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << std::endl;
        
        // Ensure threads are cleaned up even on error
        inputThreadRunning = false;
        if (inputThread.joinable()) {
            inputThread.join();
        }
        
        // Window unwinding has already destroyed the GL context. Avoid calling
        // renderer backends after a shader compilation or initialization failure.
        
        return -1;
    }

    return 0;
}

/**
 * Callback function for window resize events
 * Updates the OpenGL viewport when window is resized
 */
void framebuffer_size_callback(GLFWwindow* window, int width, int height) {
    glViewport(0, 0, width, height);
}



/**
 * Mouse callback function for camera look controls
 * 
 * Processes mouse movement to control camera orientation.
 * Handles first-mouse detection to prevent camera jumping.
 */
void mouse_callback(GLFWwindow* window, double xposIn, double yposIn) {
    float xpos = static_cast<float>(xposIn);
    float ypos = static_cast<float>(yposIn);

    static bool firstMouse = true;
    static float lastX = 800.0f / 2.0f;
    static float lastY = 600.0f / 2.0f;

    // Prevent camera jump on first mouse input
    if (firstMouse) {
        lastX = xpos;
        lastY = ypos;
        firstMouse = false;
    }

    // Calculate mouse movement delta
    float xoffset = xpos - lastX;
    float yoffset = lastY - ypos; // Reversed Y for proper camera movement

    lastX = xpos;
    lastY = ypos;

    // In mouse/GUI mode (cursor not captured) the pointer drives the UI, not the camera.
    // We still updated lastX/lastY above so re-entering mouselook doesn't snap the view.
    if (!g_cursorCaptured.load()) {
        return;
    }

    // Apply mouse movement to camera
    Camera* camera = static_cast<Camera*>(glfwGetWindowUserPointer(window));
    if (camera) {
        camera->processMouse(xoffset, yoffset);
    }
}

// Re-assert the desired cursor mode whenever the window (re)gains focus. This is what
// makes mouselook capture engage at startup and after alt-tab on Wayland, where
// GLFW_CURSOR_DISABLED is a no-op until the window actually holds pointer focus.
void window_focus_callback(GLFWwindow* window, int focused) {
    if (focused) {
        glfwSetInputMode(window, GLFW_CURSOR,
                         g_cursorCaptured.load() ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    }
}
