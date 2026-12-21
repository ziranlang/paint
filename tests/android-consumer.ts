// A program that paints, so its Android build must link the paint service.
import { print } from "ziran";
import { colorsImage, fill, openScene } from "../paint";

openScene(0, false);
fill(480, 120, 47);
print(colorsImage() ? "painted" : "no image");
