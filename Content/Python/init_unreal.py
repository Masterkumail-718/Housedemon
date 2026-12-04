"""Build the prototype on the first interactive editor launch."""
from pathlib import Path
import runpy
import unreal

def build_after_startup(_delta_seconds):
    unreal.unregister_slate_post_tick_callback(startup_handle)
    try:
        project = Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()))
        runpy.run_path(str(project / 'Scripts' / 'build_prototype.py'), run_name='__main__')
    except Exception as error:
        import traceback
        unreal.log_error('Saving Child level setup failed: ' + str(error))
        unreal.log_error(traceback.format_exc())

if not unreal.EditorAssetLibrary.does_asset_exist('/Game/Maps/PrototypeHouse'):
    startup_handle = unreal.register_slate_post_tick_callback(build_after_startup)

