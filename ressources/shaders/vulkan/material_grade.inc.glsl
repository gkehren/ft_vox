vec3 gradeSurfaceAlbedo(vec3 albedo)
{
    return gradeSaturation(gradeContrast(albedo * frame.lightParams.w, frame.visualParams.y),
                           frame.visualParams.x);
}
