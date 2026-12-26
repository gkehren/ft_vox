// Must match SectionOcclusion::Candidate.
struct SectionBox {
    ivec3 origin;
    float height;
    float margin;
    uint solidCommand;
    uint cutoutCommand;
    uint unused;
};
