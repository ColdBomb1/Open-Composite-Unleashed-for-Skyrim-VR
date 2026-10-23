from pathlib import Path
import shutil
p=Path(__file__).resolve().parent
def save(name,text):
    path=p/name;backup=p/'artifacts/v79-retained-rendering/before/OpenCompositeSkyrimVR/tests'/name
    if not backup.exists():backup.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(path,backup)
    path.write_text(text)
for name in ('afw_performance_compare_report.py','afw_submission_diagnostics_report.py'):
    text=(p/name).read_text().replace("'V76')","'V76','V79')")
    text=text.replace("build=='V76'","build in ('V76','V79')")
    text=text.replace("if 'AFW RenderPass V76 ' in line:","if 'AFW RenderPass V76 ' in line or 'AFW RenderPass V79 ' in line:")
    save(name,text)
text=(p/'afw_render_pass_report.py').read_text()
text=text.replace("if baseline['build']!='V76':","if baseline['build'] not in ('V76','V79'):")
text=text.replace("    try:\n", "    render_stages=RENDER_STAGES+EXTRA if baseline['build']=='V79' else RENDER_STAGES\n    all_stages=('render','pacing')+render_stages\n    try:\n",1)
text=text.replace('set(ALL)','set(all_stages)').replace('for s in ALL','for s in all_stages').replace('s in RENDER_STAGES','s in render_stages')
text=text.replace("ALL=('render','pacing')+RENDER_STAGES", "ALL=('render','pacing')+RENDER_STAGES\nEXTRA=('game_other_compute','game_final','game_transfers','game_native_capture')")
save('afw_render_pass_report.py',text)
