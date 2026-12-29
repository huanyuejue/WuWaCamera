namespace WuWaCamera {
    // Names match Aki.Game so the offline check can compare the compiled constants
    // with each client's enum metadata without initializing the game.
    internal static class ECharPositionState {
        internal const int Ground = 0, MechAllTerrain = 8;
    }
    internal static class ECharDirectionState {
        internal const int LockDirection = 0, AimDirection = 1, FaceDirection = 2;
    }
    internal static class ECharMoveState {
        internal const int Walk = 2, WalkStop = 3, Run = 4, RunStop = 5, Sprint = 6, SprintStop = 7;
        internal const int MechHover = 39, MechJetFlight = 40, MechHoverMoving = 44, MechHoverMoveStop = 45;

        internal static bool HoverMovement(int move) {
            return move == MechHover || move == MechHoverMoving;
        }
    }
}
