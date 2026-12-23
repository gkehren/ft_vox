#version 450
#define GAMMA 1.0
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D current;
layout(set = 0, binding = 1) uniform sampler2D history;
layout(set = 0, binding = 2) uniform sampler2D depthBuffer;
layout(push_constant) uniform PC { mat4 reproject; vec4 size; vec4 jitter; } pc; // jitter: xy ndc, z reset, w alpha
vec3 toY(vec3 c){ return vec3(dot(c,vec3(.25,.5,.25)), dot(c,vec3(.5,0.,-.5)), dot(c,vec3(-.25,.5,-.25))); }
vec3 toRgb(vec3 c){ return vec3(c.x+c.y-c.z, c.x+c.z, c.x-c.y-c.z); }
vec3 catmull(vec2 uv){
    vec2 p = uv*pc.size.zw, c = floor(p-.5)+.5, f = p-c;
    vec2 w0=f*(-.5+f*(1.-.5*f)), w1=1.+f*f*(-2.5+1.5*f), w2=f*(.5+f*(2.-1.5*f)), w3=f*f*(-.5+.5*f);
    vec2 w12=w1+w2, a=(c-1.)*pc.size.xy, b=(c+w2/w12)*pc.size.xy, d=(c+2.)*pc.size.xy;
    vec4 r = vec4(textureLod(history,vec2(b.x,a.y),0.).rgb,1.)*w12.x*w0.y
           + vec4(textureLod(history,vec2(a.x,b.y),0.).rgb,1.)*w0.x*w12.y
           + vec4(textureLod(history,b,0.).rgb,1.)*w12.x*w12.y
           + vec4(textureLod(history,vec2(d.x,b.y),0.).rgb,1.)*w3.x*w12.y
           + vec4(textureLod(history,vec2(b.x,d.y),0.).rgb,1.)*w12.x*w3.y;
    return max(r.rgb/r.a, vec3(0.));
}
void main(){
    ivec2 p = ivec2(gl_FragCoord.xy), last = textureSize(current,0)-1;
    vec3 c = vec3(0.), m = vec3(0.), s = vec3(0.);
    float nearest = 1.; ivec2 at = p;
    for (int y=-1;y<=1;++y) for (int x=-1;x<=1;++x){
        ivec2 q = clamp(p+ivec2(x,y), ivec2(0), last);
        vec3 v = toY(texelFetch(current,q,0).rgb);
        if (x==0&&y==0) c = v;
        m += v; s += v*v;
        float d = texelFetch(depthBuffer,q,0).r;
        if (d < nearest){ nearest = d; at = q; }
    }
    m /= 9.; s = sqrt(max(s/9.-m*m, vec3(0.)));
    vec2 ndc = (vec2(at)+.5)*pc.size.xy*2.-1.;
    vec4 prev = pc.reproject*vec4(ndc,nearest,1.);
    vec2 uv = gl_FragCoord.xy*pc.size.xy + .5*(prev.xy/prev.w - (ndc-pc.jitter.xy));
    if (pc.jitter.z > .5 || prev.w <= 0. || any(lessThan(uv,vec2(0.))) || any(greaterThan(uv,vec2(1.)))){
        outColor = vec4(toRgb(c),1.); return;
    }
    vec3 h = toY(catmull(uv));
    vec3 e = max(s*GAMMA, vec3(1e-4)), o = h-m;
    float k = max(max(abs(o.x/e.x),abs(o.y/e.y)),abs(o.z/e.z));
    if (k > 1.) h = m+o/k;
    outColor = vec4(clamp(toRgb(mix(h,c,pc.jitter.w)),0.,1.),1.);
}
