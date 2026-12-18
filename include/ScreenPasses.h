#pragma once
#include "Shader.h"
#include <vector>

// Only screen-sized resources are recreated when the window changes size.
class ScreenPasses {
public:
    ScreenPasses(int width, int height);
    ~ScreenPasses();
    ScreenPasses(const ScreenPasses&) = delete;
    ScreenPasses& operator=(const ScreenPasses&) = delete;
    void resize(int, int);
    void bindGBufferForWriting();
    void computeSSAO(Shader&, const glm::mat4&);
    void blurSSAO(Shader&);
    void computeSSR(Shader&, unsigned, const glm::mat4&, const glm::mat4&, const glm::vec3&);
    void applyTAA(Shader&, unsigned, const glm::mat4&, const glm::mat4&);
    void applyFXAA(Shader&, unsigned);
    void resetTemporalAccumulation() { taaFrames = 0; }

    unsigned getGPosition() const { return gPosition; }
    unsigned getGNormal() const { return gNormal; }
    unsigned getGAlbedo() const { return gAlbedo; }
    unsigned getGMetallic() const { return gMetallic; }
    unsigned getGEmission() const { return gEmission; }
    unsigned getSSAOTexture() const { return ssaoTexture; }
    unsigned getSSAOBlurTexture() const { return ssaoBlurTexture; }
    unsigned getSSRTexture() const { return ssrTexture; }
    unsigned getTAATexture() const { return taaTexture; }

private:
    void setupGBuffer();
    void setupTAA();
    void setupSSAO();
    void generateSSAOKernel();
    void generateNoiseTexture();
    void setupSSR();
    void cleanup();

    int screenWidth, screenHeight, taaFrames = 0;
    unsigned gBuffer, gPosition, gNormal, gAlbedo, gVelocity, gEmission, gMetallic, rboDepth;
    unsigned ssaoFBO, ssaoTexture, ssaoBlurFBO, ssaoBlurTexture, noiseTexture;
    unsigned ssrFBO, ssrTexture, taaFBO, taaTexture, historyTexture;
    std::vector<glm::vec3> ssaoKernel;
};
