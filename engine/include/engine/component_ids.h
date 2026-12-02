#ifndef ENGINE_COMPONENT_IDS_H
#define ENGINE_COMPONENT_IDS_H

#define MAX_COMPONENTS 64   // matches the 64 bits in ComponentMask

// Engine-owned components
enum {
    COMP_TRANSFORM = 0,
    COMP_CAMERA,
    COMP_COLLIDER,
    COMP_BIT_COUNT      // games start numbering here: COMP_BIT_COUNT + 0, +1, ...
};

#endif