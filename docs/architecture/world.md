# World, Entities and Physics

See [overview.md](overview.md) for the layering. The world layer manages entities, their
components and the game simulation. The aim is a minimal, data-oriented entity component
framework without the complexity of a general ECS library.

## 1. Entity component framework (`ember::world`)

```cpp
namespace ember::world {
struct Entity { u32 value; };                     // index:20 | generation:12

#define EMBER_COMPONENT(Type) \
    static constexpr ::ember::StringId kComponentName = ::ember::StringId{::ember::fnv1a32(#Type)}

template <typename T> class ComponentStore {      // sparse→dense, swap-remove, fixed capacity
public:
    bool init(u32 max_entities, u32 capacity, mem::Tag tag);
    T& add(Entity entity);
    void remove(Entity entity);
    T* get(Entity entity);
    std::span<T> dense();
    std::span<const Entity> owners();
};

enum class SystemPhase : u8 { Input, PrePhysics, Physics, PostPhysics, Animation, Camera, PreRender, Count };

class System {                                     // may hold state; one virtual call per system per tick
public:
    virtual ~System() = default;
    virtual void update(World& world, f32 dt) = 0;
};

struct WorldConfig { u32 max_entities; /* capacity per component type */ };

class World {
public:
    bool init(const WorldConfig& config);
    Entity create();
    void destroy(Entity entity);                   // deferred to the end of the tick
    bool alive(Entity entity) const;
    template <typename T> T& add(Entity entity);
    template <typename T> T* get(Entity entity);
    template <typename T> void remove(Entity entity);
    template <typename... Ts, typename F> void each(F&& fn);   // iterates the smallest store, mask test
    void add_system(System* system, SystemPhase phase);        // non-owning; order within a phase = add order
    void tick(f32 dt);                                         // runs systems phase by phase
};
}
```

Design points:
- **Storage.** Each component type has a dense array plus a sparse index from entity to dense
  slot. Removal swaps the last element into the gap. Iterating a component type is a linear walk
  over its dense array.
- **Capacities** come from the level manifest at load time; stores never grow mid-level.
- **Component type ids without RTTI.** `EMBER_COMPONENT(Type)` gives each component a name
  hash. Registration at init maps hashes to slots in a table of at most 64 entries, so an
  entity's set of components fits in a u64 mask.
- **Systems** are classes with one virtual `update` per tick. A virtual call per system per
  frame costs nothing measurable, and systems can keep their own state (caches, scratch arrays,
  tuning values).
- **Transforms** are kept in parent-before-child order, so one linear pass computes all world
  matrices.
- **Simulation** runs on a fixed tick: 60 Hz NTSC, 50 Hz PAL. Rendering interpolates nothing in
  v1.

### 1.1 Built-in components

| Component | Data |
|---|---|
| `Transform` | local position, rotation (quat), scale |
| `WorldTransform` | `Mat4`, written by `TransformSystem` |
| `Parent` | parent entity |
| `ModelRenderer` | model handle, flags, material overrides |
| `Animator` | skeleton, current clips, blend weights, joint palette (`Align16`) |
| `Camera` | projection parameters |
| `FollowCamera` | target, distance, pitch/yaw, spring and collision settings |
| `Light` | point light (or the one directional light) |
| `Collider` | shape (sphere/capsule/AABB/OBB), layer mask |
| `RigidBody` | velocity, mass, restitution (after the vertical slice) |
| `CharacterController` | capsule, ground state, movement settings |
| `AudioEmitter` | sound, voice handle, 3D attenuation |
| `ParticleEmitter` | emitter parameters for the VU1 particle pipeline |

### 1.2 Built-in systems

| System | Phase | Work |
|---|---|---|
| `CharacterSystem` | PrePhysics / Physics | reads input intent, moves `CharacterController` with collision sweeps |
| `TransformSystem` | PostPhysics | resolves the hierarchy into `WorldTransform` |
| `AnimationSystem` | Animation | samples clips, blends idle/walk/run/jump, composes joint palettes (VU0) |
| `FollowCameraSystem` | Camera | orbits with the right stick; spring arm with a collision sweep so the camera never clips through walls; look-ahead in the movement direction |
| `AudioEmitterSystem` | PreRender | updates 3D voice positions, starts and stops loops |
| `RenderSubmitSystem` | PreRender | submits `ModelRenderer`, lights, particles and debug draw to `renderer::View` |

### 1.3 Level loading

A `.ewld` file holds sections, portals, static batches and entity spawns. Spawns come from
glTF nodes with `extras` JSON (`{"ember": {"components": {...}}}`), resolved by the cooker
into a compact component table. Loading a section spawns its entities; unloading destroys them
and returns their memory, which tests check against the ledger.

## 2. Physics (`ember::physics`)

```cpp
namespace ember::physics {
struct RayHit { f32 t; Vec3 position; Vec3 normal; world::Entity entity; u16 surface; };
struct SweepHit { f32 t; Vec3 normal; world::Entity entity; bool start_solid; };

class CollisionWorld {
public:
    bool add_static(const assets::CollisionData& data);    // cooked quantized BVH over triangles
    void remove_static(const assets::CollisionData& data);
    bool raycast(Vec3 origin, Vec3 direction, f32 max_t, u32 layer_mask, RayHit* hit) const;
    bool sweep_capsule(const Capsule& capsule, Vec3 delta, u32 layer_mask, SweepHit* hit) const;
    u32  overlap(const Aabb& box, u32 layer_mask, std::span<world::Entity> out) const;
};

class CharacterMover {   // used by CharacterSystem: capsule sweep-and-slide, step-up, ground snap, slopes
public:
    MoveResult move(const CollisionWorld& world, CharacterState& state, Vec3 desired_velocity, f32 dt) const;
};
}
```

- **Static collision** is a quantized BVH (u16 bounds relative to each section) over triangles,
  built by `ember-world` from the glTF collision meshes. With no collision mesh, the render
  mesh is used.
- **Dynamic shapes** are sphere, capsule, AABB and OBB, broad-phased with a simple sort-and-sweep
  on one axis.
- **Character movement** is sweep-and-slide with up to 4 iterations, step-up for stairs,
  ground snapping and a maximum walkable slope. The graybox level in slice v1 is built to
  exercise exactly these cases: ramps, stairs, platforms, ledges, obstacles.
- **Rigid bodies.** Simple impulse-based spheres and boxes come after the vertical slice.
- **VU0 macro mode** speeds up batched AABB tests and BVH node tests.
- Physics runs on the same fixed tick as the world.
