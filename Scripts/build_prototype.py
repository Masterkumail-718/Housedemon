"""Import the prepared house and save the Saving Child prototype map in UE 5.4."""
import json
from pathlib import Path

import unreal as u

PROJECT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
MAP_PATH = '/Game/Maps/PrototypeHouse'
HOUSE_PATH = '/Game/House'
ASSETS = PROJECT / 'SourceAssets'
BOTTLE_PATH = '/Game/Pickups/WaterBottle'


def tune_exposure(actors):
    volume = actors.spawn_actor_from_class(u.PostProcessVolume, u.Vector(), u.Rotator())
    volume.set_actor_label('Fixed night exposure')
    volume.set_folder_path('Lighting')
    volume.set_editor_property('unbound', True)
    settings = volume.get_editor_property('settings')
    settings.set_editor_property('override_auto_exposure_bias', True)
    settings.set_editor_property('auto_exposure_bias', -4.5)
    volume.set_editor_property('settings', settings)

def import_house(layout):
    paths = u.EditorAssetLibrary.list_assets(HOUSE_PATH) if u.EditorAssetLibrary.does_directory_exist(HOUSE_PATH) else []
    objects = [u.load_asset(path) for path in paths]
    required = {'HouseShell', *layout['doors'],
                'Pickup_BrassKey', 'Pickup_FamilyPhoto', 'Pickup_Notebook',
                'Pickup_ToyBlock', 'Pickup_SpareFuse', 'Pickup_Cassette'}

    def find_meshes(values):
        return {name: obj for obj in values if isinstance(obj, u.StaticMesh)
                for name in required if obj.get_name().endswith(name)}

    meshes = find_meshes(objects)
    if required.difference(meshes):
        task = u.AssetImportTask()
        task.filename = str(ASSETS / 'HouseGeometry.glb')
        task.destination_path = HOUSE_PATH
        task.automated = True
        task.replace_existing = True
        task.save = True
        u.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        meshes = find_meshes(task.get_objects())
        if required.difference(meshes):
            meshes.update(find_meshes([u.load_asset(path) for path in u.EditorAssetLibrary.list_assets(HOUSE_PATH)]))
    missing = required.difference(meshes)
    if missing:
        raise RuntimeError('Missing modeled house meshes: ' + ', '.join(sorted(missing)))
    return meshes

def house_coordinates(layout, shell):
    bounds = shell.get_bounding_box()
    minima = [bounds.min.x, bounds.min.y]
    maxima = [bounds.max.x, bounds.max.y]

    y_axis = max(range(2), key=lambda i: maxima[i] - minima[i])
    x_axis = 1 - y_axis
    x_sign = 1 if maxima[x_axis] > abs(minima[x_axis]) else -1
    y_sign = 1 if maxima[y_axis] > abs(minima[y_axis]) else -1
    winding = x_sign * y_sign * (1 if x_axis == 0 else -1)

    def world(source):
        origin = layout['origin']
        x, y, z = [(v-o)*2.54 for v,o in zip(source,origin)]
        xy = [0,0]
        xy[x_axis] = x * x_sign
        xy[y_axis] = y * y_sign
        return u.Vector(*xy,z)

    return world, x_axis, x_sign, winding


def place_water_bottles(actors, to_world, pickup_class):
    if not u.EditorAssetLibrary.does_directory_exist(BOTTLE_PATH):
        u.EditorAssetLibrary.make_directory(BOTTLE_PATH)
    assets = [u.load_asset(path) for path in u.EditorAssetLibrary.list_assets(BOTTLE_PATH)]
    mesh = next((asset for asset in assets if isinstance(asset, u.StaticMesh)), None)
    if mesh is None:
        task = u.AssetImportTask()
        task.filename = str(ASSETS / 'WaterBottle.glb')
        task.destination_path = BOTTLE_PATH
        task.automated = True
        task.save = True
        u.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        mesh = next((asset for asset in task.get_objects() if isinstance(asset, u.StaticMesh)), None)
    if mesh is None:
        raise RuntimeError('No static mesh was imported for the water bottle.')

    base_offset = -mesh.get_bounding_box().min.z + 0.15
    placements = [
        ('Entry', -113, 331, 2.00),
        ('Living room', -140, 531, 18.84),
        ('Kitchen', 149, 690, 38.00),
        ('Upstairs', -161, 580, 141.00),
    ]
    existing = {actor.get_actor_label(): actor for actor in actors.get_all_level_actors()
                if actor.get_class() == pickup_class}
    for room, x, y, surface in placements:
        label = f'Water Bottle ({room})'
        position = to_world((x, y, surface)) + u.Vector(0, 0, base_offset)
        actor = existing.get(label) or actors.spawn_actor_from_class(pickup_class, position)
        assert actor, label
        actor.set_actor_location(position, False, False)
        actor.set_actor_label(label)
        actor.set_folder_path('Gameplay/Pickups')
        actor.set_editor_property('item_name', 'Water Bottle')
        actor.get_editor_property('item_mesh').set_static_mesh(mesh)
    u.log(f'Placed {len(placements)} water bottle pickups.')


def add_bottles_to_saved_map():
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    level = editor.get_editor_world()
    if level.get_path_name() != f'{MAP_PATH}.PrototypeHouse':
        raise RuntimeError('Open PrototypeHouse before placing the bottle pickups.')
    layout = json.loads((ASSETS / 'HouseLayout.json').read_text(encoding='utf-8'))
    shell = u.load_asset(f'{HOUSE_PATH}/HouseShell')
    to_world, *_ = house_coordinates(layout, shell)
    actors = u.get_editor_subsystem(u.EditorActorSubsystem)
    place_water_bottles(actors, to_world, u.load_class(None, '/Script/SavingChild.HousePickup'))
    assert u.EditorLoadingAndSavingUtils.save_map(level, MAP_PATH)


def build_prototype():
    if not u.SystemLibrary.get_engine_version().startswith('5.4.'):
        raise RuntimeError('Open Saving Child in Unreal Engine 5.4.')
    if u.EditorAssetLibrary.does_asset_exist(MAP_PATH):
        return
    layout = json.loads((ASSETS / 'HouseLayout.json').read_text(encoding='utf-8'))
    meshes = import_house(layout)
    shell = meshes['HouseShell']
    world, x_axis, x_sign, winding = house_coordinates(layout, shell)

    def heading(start,end):
        return (world(end)-world(start)).rotator()

    body = shell.get_editor_property('body_setup')
    body.set_editor_property('collision_trace_flag',u.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE)
    body.set_editor_property('double_sided_geometry',True)
    assert u.EditorAssetLibrary.save_loaded_asset(shell,False)

    actors = u.get_editor_subsystem(u.EditorActorSubsystem)
    u.EditorAssetLibrary.make_directory('/Game/Maps')
    world_level = u.EditorLoadingAndSavingUtils.new_blank_map(False)
    assert world_level

    def place(cls, label, pos, folder, rotation=u.Rotator()):
        actor = actors.spawn_actor_from_class(cls,world(pos),rotation)
        assert actor, label
        actor.set_actor_label(label)
        actor.set_folder_path(folder)
        return actor

    model = actors.spawn_actor_from_object(shell,u.Vector())
    assert model
    model.set_actor_location(u.Vector(), False, False)
    model.set_actor_label('Pasha house - architecture and furnishings')
    model.set_folder_path('House')
    model.static_mesh_component.set_collision_profile_name('BlockAll')
    model.static_mesh_component.set_editor_property('mobility',u.ComponentMobility.STATIC)

    door_class = u.load_class(None,'/Script/SavingChild.HouseDoor')
    assert door_class
    for key, spec in layout['doors'].items():
        label = spec['name']
        start = spec['origin']
        actor = place(door_class, label.title(), start, 'Doors')
        comp = actor.get_editor_property('door_mesh')
        comp.set_static_mesh(meshes[key])
        comp.set_relative_location(u.Vector(),False,False)
        comp.set_relative_scale3d(u.Vector(1,1,1))
        actor.set_editor_property('door_name',label.lower())
        yaw = spec['angle'] * winding
        if label=='Front':
            yaw = 93 * winding
        offset = u.Rotator(0,0,yaw)
        if spec['lift']:
            offset = u.Rotator(0,-90*x_sign,0) if x_axis == 0 else u.Rotator(90*x_sign,0,0)
        actor.set_editor_property('open_offset',offset)
        if label == 'Patio':
            direction = heading((-125.78,665.21,2),(-100.32,690.66,2))
            actor.set_editor_property('collision_yaw', direction.yaw)
            actor.set_editor_property('collision_width', 91.4)

    spawn = (-96.2,239,39)
    place(u.PlayerStart,'Front porch start',spawn,'Gameplay',heading(spawn,(-96.2,306.086,39)))

    pickup_class = u.load_class(None,'/Script/SavingChild.HousePickup')
    assert pickup_class
    pickup_data = [
        ('Brass Key','BrassKey',(-180,355,54.92)),
        ('Family Photo','FamilyPhoto',(-282,437,31.30)),
        ('Notebook','Notebook',(-151,531,18.94)),
        ('Toy Block','ToyBlock',(-25,590,44.48)),
        ('Spare Fuse','SpareFuse',(155,690,40.35)),
        ('Cassette','Cassette',(-172,580,141.48)),
    ]
    for name, mesh_name, pos in pickup_data:
        actor = place(pickup_class,name,pos,'Gameplay/Pickups')
        actor.set_editor_property('item_name',name)
        actor.get_editor_property('item_mesh').set_static_mesh(meshes['Pickup_'+mesh_name])

    place_water_bottles(actors, world, pickup_class)

    def point(label,pos,power,radius,color,shadows=True):
        light = place(u.PointLight,label,pos,'Lighting').point_light_component
        light.set_editor_property('mobility',u.ComponentMobility.MOVABLE)
        light.set_editor_property('intensity_units',u.LightUnits.CANDELAS)
        light.set_intensity(power)
        light.set_attenuation_radius(radius)
        light.set_light_color(u.LinearColor(*color))
        light.set_cast_shadows(shadows)

    warm=(1,.70,.44)
    cold=(.52,.67,1)
    for args in [
        ('Porch lamp',(-96,277,92),285,620,warm),
        ('Entry hall',(-117,394,93),87,435,warm),
        ('Study spill',(-267,405,90),51,345,warm),
        ('Front sitting room',(39,350,96),48,400,cold),
        ('Main living room',(-214,540,95),48,535,warm),
        ('Back sitting room',(-57,623,95),64,455,cold),
        ('Kitchen spill',(101,706,97),44,435,warm),
        ('Garage light',(343,430,98),50,420,cold),
        ('Workshop spill',(326,545,93),46,440,warm),
        ('Garage rec room',(348,727,94),55,450,warm),
        ('Upper landing',(-68,473,214),51,420,warm),
        ('Upper hall',(82,477,213),39,390,cold),
        ('Upstairs west room',(-175,555,211),37,380,cold),
        ('Upstairs east room',(280,357,212),39,410,warm),
        ('Upstairs rear room',(311,558,214),38,410,cold),
        ('Patio moonlight',(-160,796,227),135,800,cold),
    ]:
        point(*args)

    moon_actor = place(u.DirectionalLight, 'Night exterior', (-96,270,400), 'Lighting', u.Rotator(0,-38,132))
    moon = moon_actor.get_component_by_class(u.DirectionalLightComponent)
    moon.set_editor_property('mobility',u.ComponentMobility.MOVABLE)
    moon.set_intensity(.08)
    moon.set_light_color(u.LinearColor(.45,.60,1))
    tune_exposure(actors)
    view = (-205, 128, 143)
    u.get_editor_subsystem(u.UnrealEditorSubsystem).set_level_viewport_camera_info(
        world(view), heading(view, (55, 365, 118)))
    assert u.EditorLoadingAndSavingUtils.save_map(world_level, MAP_PATH)

    u.log('Saving Child prototype house is ready. Press Play.')


if __name__ == '__main__':
    build_prototype()


