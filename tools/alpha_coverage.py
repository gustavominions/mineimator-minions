import argparse
import json
from pathlib import Path
import sys

from compare_shots import background_request, decoded_frame, read_bounded, specification
from contact_sheet import NATIVE_FIELDS, checked_path
from review_shot import require


def coverage(image, thresholds, safe_area=None):
    width,height=image.size
    counts=[0]*256
    bounds=[[width,height,0,0] for _ in range(256)]
    edges=[[0]*5 for _ in range(256)]
    outside=[0]*256 if safe_area is not None else None
    for index,alpha in enumerate(image.getchannel("A").getdata()):
        if not alpha:
            continue
        y,x=divmod(index,width)
        counts[alpha]+=1
        box=bounds[alpha]
        box[0],box[1]=min(box[0],x),min(box[1],y)
        box[2],box[3]=max(box[2],x+1),max(box[3],y+1)
        top,bottom,left,right=y==0,y==height-1,x==0,x==width-1
        if top or bottom or left or right:
            edge=edges[alpha]
            edge[0]+=top
            edge[1]+=bottom
            edge[2]+=left
            edge[3]+=right
            edge[4]+=1
        if outside is not None:
            outside[alpha]+=not (safe_area[0]<=x<safe_area[2] and safe_area[1]<=y<safe_area[3])
    total=outside_total=0
    combined=[width,height,0,0]
    edge_total=[0]*5
    requested=set(thresholds)
    rows={}
    for alpha in range(255,0,-1):
        if counts[alpha]:
            total+=counts[alpha]
            box=bounds[alpha]
            combined[0],combined[1]=min(combined[0],box[0]),min(combined[1],box[1])
            combined[2],combined[3]=max(combined[2],box[2]),max(combined[3],box[3])
            for k in range(5):
                edge_total[k]+=edges[alpha][k]
            if outside is not None:
                outside_total+=outside[alpha]
        if alpha in requested:
            row={"threshold":alpha,"covered_pixels":total,"covered_fraction":total/(width*height),
                 "bbox":combined.copy() if total else None,
                 "edge_pixels":dict(zip(("top","bottom","left","right","unique"),edge_total))}
            if outside is not None:
                row["safe_area"]={"inside_pixels":total-outside_total,"outside_pixels":outside_total,
                                  "outside_fraction_of_covered":outside_total/total if total else None}
            rows[alpha]=row
    return [rows[alpha] for alpha in thresholds]


def review_coverage(report,read_png,thresholds,safe_area=None):
    from PIL import Image

    spec=specification(report)
    camera,frames,width,height,renderer,samples,_=spec
    require(background_request(report),"alpha coverage requires a review with requested background removal")
    require(renderer in ("standard","realistic"),"unsupported transparent review renderer")
    require(thresholds and all(type(n) is int and 1<=n<=255 for n in thresholds) and
            len(thresholds)==len(set(thresholds)),"choose distinct alpha thresholds from 1 to 255")
    if safe_area is not None:
        require(len(safe_area)==4 and all(type(n) is int for n in safe_area),"invalid safe area coordinates")
        x0,y0,x1,y1=safe_area
        require(0<=x0<x1<=width and 0<=y0<y1<=height,"safe area must be inside the frame")
        safe_area=list(safe_area)
    native_samples=None
    rows=[]
    for index,frame in enumerate(frames):
        meta=report["frames"][index]["native"]
        require(isinstance(meta,dict) and set(meta)==NATIVE_FIELDS,"unexpected native frame settings")
        image,_,_,actual=decoded_frame(report,index,spec,read_png,Image)
        if native_samples is None:
            native_samples=actual
        require(actual==native_samples and (renderer=="realistic" or actual==1),"mixed native effective sample counts")
        rows.append({"frame":frame,"coverage":coverage(image,thresholds,safe_area)})
    result={"version":1,"camera_save_id":camera,"requested_frames":frames,
            "render":{"width":width,"height":height,"renderer":renderer,"samples":samples,"remove_background":True},
            "native_samples":native_samples,"thresholds":list(thresholds),"frames":rows,
            "method":"alpha >= threshold in native display-encoded PNG; all qualifying pixels, no weighting; fixed half-open frame-coordinate boxes; edge corners counted once per edge and once in unique",
            "interpretation":"whole image alpha coverage, not object or character segmentation, verified camera pose or an aesthetic score"}
    if safe_area is not None:
        result["safe_area"]=safe_area
    return result


def main():
    parser=argparse.ArgumentParser(description="measure spatial alpha coverage in a local transparent shot review")
    parser.add_argument("manifest",type=Path)
    parser.add_argument("--threshold",type=int,action="append",required=True,help="inclusive alpha threshold from 1 to 255; repeat for distinct thresholds")
    parser.add_argument("--safe-area",type=int,nargs=4,metavar=("X0","Y0","X1","Y1"),help="optional fixed half-open rectangle in frame pixels")
    args=parser.parse_args()
    try:
        manifest=checked_path(args.manifest)
        report=json.loads(read_bounded(manifest))
        result=review_coverage(report,lambda name:read_bounded(checked_path(manifest.parent/name)),args.threshold,args.safe_area)
        print(json.dumps(result,indent=2,allow_nan=False))
    except (ImportError,KeyError,TypeError,ValueError,OSError,OverflowError) as error:
        print(f"alpha coverage failed: {error}",file=sys.stderr)
        return 1
    return 0


if __name__=="__main__":
    sys.exit(main())
