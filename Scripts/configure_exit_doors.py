"""Import exit sounds and tag the prototype exits in Unreal Editor 5.4.

Run via Tools > Execute Python Script or the UnrealEditor-Cmd Python commandlet.
The optional HOUSE_LOCK_RATTLE_WAV environment variable overrides the Downloads path.
"""
import json
import math
import os
import random
import struct
import sys
import wave
from pathlib import Path

import unreal as u

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
from build_prototype import ASSETS, HOUSE_PATH, MAP_PATH, house_coordinates

AUDIO = '/Game/Audio'
FRONT = 'Door_Front'
EXIT_MESHES = {
    FRONT,
    'Door_DrivewayBay1',
    'Door_DrivewayBay2',
    'Door_OutsideGarageLeft',
    'Door_OutsideGarageRight',
    'Door_Patio',
    'Door_Pool',
    'Door_Side',
}


def write_placeholder(path, rattle=False):
    """Create a reproducible temporary 16-bit mono source for the missing effect."""
    rate = 44100
    rng = random.Random(151)
    impacts = (0., .09, .18, .25) if rattle else (0., .026)
    duration = .42 if rattle else .34
    lowpass = 0.
    samples = bytearray()
    for index in range(round(duration * rate)):
        time = index / rate
        noise = rng.uniform(-1., 1.)
        lowpass += .16 * (noise - lowpass)
        value = 0.
        for impact in impacts:
            age = time - impact
            if age < 0.:
                break
            if rattle:
                value += math.exp(-age * 46.) * (.22 * noise + .17 * math.sin(2. * math.pi * 690. * age))
            else:
                value += math.exp(-age * 25.) * (
                    .24 * math.sin(2. * math.pi * 90. * age) + .33 * lowpass + .12 * noise)
        gain = min(time / .002, 1.) * min((duration - time) / .022, 1.)
        samples.extend(struct.pack('<h', round(32767 * max(-1., min(1., value * gain)))))
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), 'wb') as output:
        output.setparams((1, 2, rate, 0, 'NONE', 'not compressed'))
        output.writeframes(samples)


def read_wave(path):
    try:
        with wave.open(str(path), 'rb') as source:
            return source.getnframes() > 0
    except (OSError, EOFError, wave.Error):
        return False


def import_sound(path, name):
    asset_path = f'{AUDIO}/{name}'
    asset = u.EditorAssetLibrary.load_asset(asset_path) if u.EditorAssetLibrary.does_asset_exist(asset_path) else None
    if asset is None:
        task = u.AssetImportTask()
        task.set_editor_property('filename', str(path))
        task.set_editor_property('destination_path', AUDIO)
        task.set_editor_property('destination_name', name)
        task.set_editor_property('automated', True)
        task.set_editor_property('save', True)
        u.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        asset = next((obj for obj in task.get_objects() if isinstance(obj, u.SoundWave)), None)
    if not isinstance(asset, u.SoundWave):
        raise RuntimeError(f'Expected SoundWave at {asset_path}')
    if asset.get_path_name() != f'{asset_path}.{name}':
        raise RuntimeError(f'Unexpected imported path: {asset.get_path_name()}')
    if not u.EditorAssetLibrary.save_loaded_asset(asset, True):
        raise RuntimeError(f'Could not save {asset_path}')
    u.log(f'EXIT_AUDIO {asset.get_path_name()} duration={asset.get_editor_property("duration"):.3f}s')


def import_exit_audio():
    folder = SCRIPT_DIR.parent / 'Saved' / 'ExitAudioSources'
    rattle = Path(os.environ.get('HOUSE_LOCK_RATTLE_WAV', Path.home() / 'Downloads' / 'DoorKnobRattlelocked.wav'))
    if u.EditorAssetLibrary.does_asset_exist(f'{AUDIO}/SC_LockedDoorRattle') or read_wave(rattle):
        import_sound(rattle, 'SC_LockedDoorRattle')
    else:
        u.log_warning(f'Locked door WAV is unreadable: {rattle}. Installing a named placeholder.')
        fallback = folder / 'SC_LockedDoorRattle_Placeholder.wav'
        write_placeholder(fallback, rattle=True)
        import_sound(fallback, 'SC_LockedDoorRattle_Placeholder')
    slam = folder / 'SC_DoorSlam_Placeholder.wav'
    write_placeholder(slam)
    import_sound(slam, 'SC_DoorSlam_Placeholder')


def tag_prototype():
    level = u.EditorLoadingAndSavingUtils.load_map(MAP_PATH)
    actors = u.get_editor_subsystem(u.EditorActorSubsystem)
    door_class = u.load_class(None, '/Script/SavingChild.HouseDoor')
    by_mesh = {}
    for actor in actors.get_all_level_actors():
        if actor.get_class() != door_class:
            continue
        mesh = actor.get_editor_property('door_mesh').get_editor_property('static_mesh')
        if mesh:
            by_mesh.setdefault(mesh.get_name(), []).append(actor)
    invalid = [name for name in EXIT_MESHES if len(by_mesh.get(name, [])) != 1]
    if invalid:
        raise RuntimeError(f'Expected one prototype door per mesh: {sorted(invalid)}')

    layout = json.loads((ASSETS / 'HouseLayout.json').read_text(encoding='utf-8'))
    shell = u.load_asset(f'{HOUSE_PATH}/HouseShell')
    to_world, *_ = house_coordinates(layout, shell)
    # These source coordinates only configure this map. The runtime uses the
    # tagged actor's local inward hint to orient its collision-derived plane.
    inward = to_world((-96.2, 331., 2.)) - to_world((-96.2, 239., 2.))
    front = by_mesh[FRONT][0]
    local_hint = u.MathLibrary.inverse_transform_direction(front.get_actor_transform(), inward)
    length = math.hypot(local_hint.x, local_hint.y)
    front.set_editor_property('entry_inward_hint', u.Vector(local_hint.x / length, local_hint.y / length, 0.))

    for mesh_name, doors in by_mesh.items():
        for door in doors:
            tags = [str(tag) for tag in door.tags if str(tag) not in {'ExitDoor', 'FrontDoor'}]
            if mesh_name in EXIT_MESHES:
                tags.append('ExitDoor')
            if mesh_name == FRONT:
                tags.append('FrontDoor')
            if [str(tag) for tag in door.tags] != tags:
                door.set_editor_property('tags', tags)
            if mesh_name in EXIT_MESHES:
                u.log(f'EXIT_TAG {mesh_name} {door.get_actor_label()} {tags}')
    if not u.EditorLoadingAndSavingUtils.save_map(level, MAP_PATH):
        raise RuntimeError('Could not save PrototypeHouse exit tag changes')


if __name__ == '__main__':
    import_exit_audio()
    tag_prototype()
