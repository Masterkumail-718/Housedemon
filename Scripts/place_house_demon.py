"""Install the walking demon and indoor patrol in PrototypeHouse in Unreal 5.4."""
from pathlib import Path
import sys
import unreal as u
sys.path.insert(0, str(Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())) / 'Scripts'))
from build_prototype import MAP_PATH, HOUSE_PATH, ASSETS, house_coordinates
import json

world = u.EditorLoadingAndSavingUtils.load_map(MAP_PATH)
actors = u.get_editor_subsystem(u.EditorActorSubsystem)
shell = u.load_asset(HOUSE_PATH + '/HouseShell')
to_world, *_ = house_coordinates(json.loads((ASSETS/'HouseLayout.json').read_text()), shell)
by_label = {a.get_actor_label():a for a in actors.get_all_level_actors()}
rooms = [to_world((x,y,3)) for x,y in [(-117,394),(-214,540),(-57,623),(101,706),(-267,405),(39,350)]]
nav = by_label.get('House patrol navigation')
if not nav:
    nav = actors.spawn_actor_from_class(u.NavMeshBoundsVolume, u.Vector())
    nav.set_actor_label('House patrol navigation')
    nav.set_folder_path('Gameplay')
_, ext = nav.get_actor_bounds(False)
scale = nav.get_actor_scale3d()
a,b = to_world((-340,165,-24)),to_world((440,800,245))
nav.set_actor_scale3d(u.Vector(abs(a.x-b.x)*scale.x/(2*ext.x),abs(a.y-b.y)*scale.y/(2*ext.y),abs(a.z-b.z)*scale.z/(2*ext.z)))
nav.set_actor_location((a+b)*.5,False,False)
house = next(a for a in by_label.values() if isinstance(a,u.StaticMeshActor) and a.static_mesh_component.static_mesh == shell)
proxy = by_label.get('Indoor navigation surface')
if not proxy:
    proxy = actors.spawn_actor_from_class(u.load_class(None,'/Script/SavingChild.HouseNavigationSurface'),house.get_actor_location())
    proxy.set_actor_label('Indoor navigation surface')
    proxy.set_folder_path('Gameplay')
proxy.set_actor_transform(house.static_mesh_component.get_world_transform(),False,False)
proxy.root_component.set_static_mesh(shell)
house.static_mesh_component.set_editor_property('can_ever_affect_navigation',False)
cache = u.load_asset('/Game/HouseDemon_PanelMoves/DemonWalkCycle')
assert cache
for mat in cache.get_editor_property('materials'):
    mat.set_editor_property('used_with_geometry_cache', True)
    assert u.EditorAssetLibrary.save_loaded_asset(mat, False)
demon = by_label.get('House Demon')
if not demon:
    demon = actors.spawn_actor_from_class(u.load_class(None,'/Script/SavingChild.HouseDemon'),rooms[2]+u.Vector(0,0,94))
    demon.set_actor_label('House Demon')
    demon.set_folder_path('Gameplay')
demon.set_actor_location(rooms[2]+u.Vector(0,0,94),False,False)
demon.set_editor_property('room_locations',rooms)
comp = demon.get_component_by_class(u.GeometryCacheComponent)
comp.set_geometry_cache(cache)
comp.set_relative_location(u.Vector(0,0,-92),False,False)
comp.set_relative_rotation(u.Rotator(0,0,-90),False,False)
comp.set_relative_scale3d(u.Vector(1.9,1.9,1.9))
assert abs(comp.get_duration()-1.2)<.05, comp.get_duration()
demon.call_method('ValidatePatrol')
rec = next(a for a in actors.get_all_level_actors() if isinstance(a, u.RecastNavMesh))
start = u.NavigationSystemV1.project_point_to_navigation(world, rooms[2], rec, None, u.Vector(80,80,30))
assert start
points = []
offsets = sorted(((x,y) for x in range(-180,181,30) for y in range(-180,181,30)),
                 key=lambda xy: xy[0]**2 + xy[1]**2)
for room in rooms:
    for x,y in offsets:
        point = u.NavigationSystemV1.project_point_to_navigation(
            world, room + u.Vector(x,y,0), rec, None, u.Vector(25,25,25))
        if point:
            path = u.NavigationSystemV1.find_path_to_location_synchronously(world,start,point)
            if path and path.is_valid() and not path.is_partial():
                points.append(point)
                break
assert len(points) == len(rooms), points
demon.set_actor_location(points[2]+u.Vector(0,0,94),False,False)
demon.set_editor_property('room_locations',points)
assert u.EditorLoadingAndSavingUtils.save_map(world,MAP_PATH)
u.log_warning('DEMON SAVED '+str(demon.get_actor_location())+' patrol '+str(rooms)+' nav bounds '+str(nav.get_actor_bounds(False)))


