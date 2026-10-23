"""Render recorded GPU pixels for visual stage inspection; no reconstruction."""
import argparse
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from afw_hand_trail_audit import load

def render(sample, output):
    fields, layouts, p, crop = load(sample)
    output.mkdir(parents=True, exist_ok=True)
    tiles = []
    for name, title in [
        ('history-color','Previous same-eye color'),
        ('other-color','Current other-eye color'),
        ('target-color','Retained target: NOT native world goal'),
        ('after-history','After history (unknown shown black)'),
        ('after-stereo','After stereo fill'),
        ('after-native-hands','Final after native hands')]:
        rgb = np.rint(np.clip(p[name][...,:3],0,1)*255).astype('uint8')
        image = Image.fromarray(rgb)
        image.save(output/(name+'.png'))
        tile = Image.new('RGB',(640,670),(24,24,24))
        tile.paste(image.resize((640,640)),(0,30))
        ImageDraw.Draw(tile).text((10,9),title,fill='white')
        tiles.append(tile)
    sheet=Image.new('RGB',(1920,1340))
    for i,tile in enumerate(tiles): sheet.paste(tile,((i%3)*640,(i//3)*670))
    sheet.save(output/'stages.png')
    for name in ['history-mask','target-mask','other-mask']:
        Image.fromarray(p[name][...,0].astype('uint8')).save(output/(name+'.png'))
    for image_name, mask_name in [('history-color','history-mask'),('other-color','other-mask'),('target-color','target-mask'),('after-native-hands','target-mask')]:
        mask=p[mask_name][...,0]==255
        interior=mask.copy()
        interior[1:] &= mask[:-1];interior[:-1] &= mask[1:]
        interior[:,1:] &= mask[:,:-1];interior[:,:-1] &= mask[:,1:]
        border=mask & ~interior
        rgb=np.rint(np.clip(p[image_name][...,:3],0,1)*255).astype('uint8')
        rgb[border]=[0,255,255]
        Image.fromarray(rgb).save(output/(image_name+'-mask-outline.png'))
    print(f'{sample.name}: eye={fields["eye"]} generation={fields["generation"]} original_crop={crop} -> {output}')

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture',type=Path);parser.add_argument('output',type=Path)
    args=parser.parse_args()
    for sample in sorted(args.capture.glob('sample-*-eye-*')):render(sample,args.output/sample.name)
