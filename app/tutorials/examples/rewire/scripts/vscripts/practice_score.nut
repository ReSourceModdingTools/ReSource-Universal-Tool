// Practice script 2: counts points.

global function Practice_AddPoints
global function Practice_ResetPoints

struct
{
	int practiceScore = 0
} file

void function Practice_AddPoints( int points )
{
	file.practiceScore += points
	printt( "Score is now", file.practiceScore )
}

void function Practice_ResetPoints()
{
	file.practiceScore = 0
	printt( "Score was reset" )
}
