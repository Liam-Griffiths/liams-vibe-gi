#include "Shader.h"
#include "GLHeaders.h"
#include <fstream>
#include <sstream>
#include <stdexcept>

void Shader::attach(const char* path, unsigned type) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error(std::string("Cannot read ") + path);
    std::ostringstream source;
    source << file.rdbuf();
    std::string code = source.str();
    const char* data = code.c_str();
    GLuint stage = glCreateShader(type);
    glShaderSource(stage, 1, &data, nullptr);
    glCompileShader(stage);
    GLint ok;
    glGetShaderiv(stage, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(stage, sizeof(log), nullptr, log);
        glDeleteShader(stage);
        throw std::runtime_error(std::string(path) + "\n" + log);
    }
    glAttachShader(ID, stage);
    glDeleteShader(stage);
}

void Shader::link() {
    glLinkProgram(ID);
    GLint ok;
    glGetProgramiv(ID, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(ID, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
}

Shader::Shader(const char* vertex, const char* fragment, const char* geometry) : ID(glCreateProgram()) {
    try {
        attach(vertex, GL_VERTEX_SHADER);
        if (geometry) attach(geometry, GL_GEOMETRY_SHADER);
        attach(fragment, GL_FRAGMENT_SHADER);
        link();
    } catch (...) {
        glDeleteProgram(ID);
        throw;
    }
}

Shader::Shader(const char* compute) : ID(glCreateProgram()) {
    try {
        attach(compute, GL_COMPUTE_SHADER);
        link();
    } catch (...) {
        glDeleteProgram(ID);
        throw;
    }
}

Shader::~Shader() { glDeleteProgram(ID); }

void Shader::use() {
    glUseProgram(ID);
}

void Shader::setBool(const std::string &name, bool value) const {
    glUniform1i(glGetUniformLocation(ID, name.c_str()), (int)value);
}

void Shader::setInt(const std::string &name, int value) const {
    glUniform1i(glGetUniformLocation(ID, name.c_str()), value);
}

void Shader::setFloat(const std::string &name, float value) const {
    glUniform1f(glGetUniformLocation(ID, name.c_str()), value);
}

void Shader::setVec2(const std::string &name, const glm::vec2 &value) const {
    glUniform2fv(glGetUniformLocation(ID, name.c_str()), 1, &value[0]);
}

void Shader::setVec3(const std::string &name, const glm::vec3 &value) const {
    glUniform3fv(glGetUniformLocation(ID, name.c_str()), 1, &value[0]);
}

void Shader::setMat4(const std::string &name, const glm::mat4 &mat) const {
    glUniformMatrix4fv(glGetUniformLocation(ID, name.c_str()), 1, GL_FALSE, &mat[0][0]);
}
