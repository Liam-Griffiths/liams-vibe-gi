#version 430 core
layout(triangles) in;
layout(triangle_strip, max_vertices=3) out;
in vec3 vertexNormal[];
in vec2 vertexUV[];
out vec3 volumePosition;
out vec3 surfaceNormal;
out vec2 texCoord;

void main() {
    // Rasterize once along the dominant axis to maximize projected coverage.
    vec3 a = gl_in[0].gl_Position.xyz;
    vec3 n = abs(cross(gl_in[1].gl_Position.xyz - a, gl_in[2].gl_Position.xyz - a));
    for (int i = 0; i < 3; ++i) {
        vec3 p = gl_in[i].gl_Position.xyz;
        vec2 xy = n.x > max(n.y, n.z) ? p.yz : (n.y > n.z ? p.xz : p.xy);
        gl_Position = vec4(xy * 2.0 - 1.0, 0, 1);
        volumePosition = p;
        surfaceNormal = vertexNormal[i];
        texCoord = vertexUV[i];
        EmitVertex();
    }
    EndPrimitive();
}
