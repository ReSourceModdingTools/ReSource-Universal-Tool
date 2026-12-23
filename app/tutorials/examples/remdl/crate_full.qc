// Practice crate for the ReMDL tutorial. Text after // is a note for people.
$modelname "props/tutorial_crate_full.mdl"
$staticprop
$body "crate" "crate.smd"
$cdmaterials ""
$collisionmodel "crate_hull.smd"
{
	$mass 20
}
$bodygroup "lid"
{
	studio "crate_lid.smd"
	blank
}
$lod 20
{
	replacemodel "crate.smd" "crate_low.smd"
}
$texturegroup "skins"
{
	{ "tutorial/crate" }
	{ "tutorial/crate_blue" }
}
$skinname 1 "Blue"
