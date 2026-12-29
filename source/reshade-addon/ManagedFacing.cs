using System;
using System.IO;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace WuWaCamera {
    public static partial class ManagedFacing {
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
        private delegate int Query(IntPtr pawn, int allowed, float forward, float right, float worldX, float worldY);
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
        private delegate void Observe(IntPtr pawn, int result, int error);
        private static Query query;
        private static Observe observe;
        private static Action<object, bool> original;
        private static string controlFile;
        private static string token;
        private static long lastControl;
        private static bool enabled;
        private static bool faulted;
        private static Type inputType;
        private static Type actorType;
        private static MethodInfo setter;
        private static MethodInfo projectCamera;
        private static object projectedDirection;
        private static bool projectionUnavailable;
        [ThreadStatic] private static object reverseInput;
        [ThreadStatic] private static IntPtr reversePawn;
        [ThreadStatic] private static long reverseTick;
        [ThreadStatic] private static float reverseYaw;
        [ThreadStatic] private static bool released;

        // Use the game's gravity-plane projection without activating its tag/rotation lock.
        private static bool TryCameraYaw(object input, out float yaw) {
            yaw = 0;
            if (projectionUnavailable) return false;
            if (projectCamera == null) {
                FieldInfo scratch = inputType.GetField("TempVector2", BindingFlags.Instance | BindingFlags.NonPublic);
                if (scratch == null) { projectionUnavailable = true; return false; }
                Type vector = scratch.FieldType;
                projectCamera = inputType.GetMethod("CalculateMoveDirection", BindingFlags.Instance | BindingFlags.NonPublic,
                    null, new Type[] { vector }, null);
                MethodInfo create = vector.GetMethod("Create", BindingFlags.Static | BindingFlags.Public, null,
                    new Type[] { typeof(double), typeof(double), typeof(double) }, null);
                if (projectCamera == null || create == null) { projectionUnavailable = true; return false; }
                projectedDirection = create.Invoke(null, new object[] { 0.0, 0.0, 0.0 });
            }
            projectCamera.Invoke(input, new object[] { projectedDirection });
            double x = Convert.ToDouble(Member(projectedDirection, "X"));
            double y = Convert.ToDouble(Member(projectedDirection, "Y"));
            double length = x*x + y*y;
            if (!(length > 0.0001 && length <= 1.001)) return false;
            yaw = (float)(Math.Atan2(y, x) * 180.0 / Math.PI);
            return true;
        }
        private static object backwardStopInput,backwardStopMove;
        private static bool backwardStopOwned;
        private static long sprintStopGraceUntil;
        [ThreadStatic] private static bool reentered;

        public static void Initialize(IntPtr queryPointer, IntPtr observerPointer, string path, int processId) {
            ManagedCompatibility.Verify();
            query = (Query)Marshal.GetDelegateForFunctionPointer(queryPointer, typeof(Query));
            observe = (Observe)Marshal.GetDelegateForFunctionPointer(observerPointer, typeof(Observe));
            controlFile = path;
            token = "ENABLE_MANAGED_FACING_01 " + processId;
            foreach (Assembly assembly in ManagedCompatibility.Assemblies) {
                if (assembly.GetName().Name != "Aki.Game") continue;
                inputType = assembly.GetType("CharacterInputComponent", true);
                actorType = assembly.GetType("CharacterActorComponent", true);
                setter = actorType.GetMethod("SetInputRotatorByNumber", new Type[] { typeof(float), typeof(float), typeof(float) });
            }
            if (inputType == null || actorType == null || setter == null) throw new InvalidOperationException("Missing facing contract");
        }

        public static void SetOriginal(IntPtr trampoline) {
            // Managed calli preserves managed argument roots and return frames.
            DynamicMethod method = new DynamicMethod("WuWaOriginalInputFacing", typeof(void), new Type[] { typeof(object), typeof(bool) }, typeof(ManagedFacing), true);
            ILGenerator il = method.GetILGenerator();
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldarg_1);
            il.Emit(OpCodes.Ldc_I8, trampoline.ToInt64());
            il.Emit(OpCodes.Conv_I);
            il.EmitCalli(OpCodes.Calli, CallingConventions.Standard, typeof(void), new Type[] { typeof(object), typeof(bool) }, null);
            il.Emit(OpCodes.Ret);
            original = (Action<object, bool>)method.CreateDelegate(typeof(Action<object, bool>));
        }

        private static FieldInfo Field(Type type, string name) {
            for (Type current = type; current != null; current = current.BaseType) {
                FieldInfo field = current.GetField(name, BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly);
                if (field != null) return field;
            }
            throw new MissingFieldException(type.FullName, name);
        }
        private static object Read(object value, string name) { return Field(value.GetType(), name).GetValue(value); }
        private static object Member(object value, string name) {
            PropertyInfo property = value.GetType().GetProperty(name, BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic);
            return property != null ? property.GetValue(value, null) : Read(value, name);
        }
        private static object Call(object value, string name) {
            for (Type type = value.GetType(); type != null; type = type.BaseType) {
                MethodInfo method = type.GetMethod(name, BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly, null, Type.EmptyTypes, null);
                if (method != null) return method.Invoke(value, null);
            }
            throw new MissingMethodException(value.GetType().FullName, name);
        }

        private static void ReleaseBackwardStop() {
            if(backwardStopOwned && (bool)Read(backwardStopMove,"ForceExitStateStop"))
                Field(backwardStopMove.GetType(),"ForceExitStateStop").SetValue(backwardStopMove,false);
            backwardStopInput=backwardStopMove=null;backwardStopOwned=false;
        }
        private static void UpdateBackwardStop(object input,object movement,object state,bool admitted,float forward,float right) {
            if(!ReferenceEquals(backwardStopMove,movement))ReleaseBackwardStop();
            bool backward=forward< -0.0001f,stationary=Math.Abs(forward)<=0.0001f&&Math.Abs(right)<=0.0001f;
            int move=Convert.ToInt32(Call(state,"get_MoveState"));
            bool stopping=move==ECharMoveState.WalkStop||move==ECharMoveState.RunStop||
                move==ECharMoveState.SprintStop||(bool)Read(movement,"IsMoving");
            if(!admitted||(!backward&&(!stationary||!stopping))){ReleaseBackwardStop();return;}
            backwardStopInput=input;backwardStopMove=movement;
            // The game's animation controller copies this into ForceExitStateStopRef before locomotion transitions.
            if(!(bool)Read(movement,"ForceExitStateStop")){
                Field(movement.GetType(),"ForceExitStateStop").SetValue(movement,true);backwardStopOwned=true;
            }
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static void Facing(object input, bool clear) {
            original(input, clear);
            if(backwardStopInput!=null&&(!ReferenceEquals(backwardStopInput,input)||faulted))ReleaseBackwardStop();
            if (reentered || faulted || input == null || input.GetType() != inputType) return;
            reentered = true;
            bool continuing = ReferenceEquals(reverseInput, input);
            reverseInput = null;
            IntPtr pawn = IntPtr.Zero;
            try {
                object actor = Read(input, "ActorComp");
                if (actor == null || !actorType.IsInstanceOfType(actor)) return;
                bool derivedActor = actor.GetType() != actorType;
                object native = Read(actor, "ActorInternal");
                if (native == null) return;
                pawn = (IntPtr)Read(native, "_NativePtr");
                if (pawn == IntPtr.Zero) return;
                if (derivedActor && query(pawn,-5,0,0,0,0) == 0) return;
                long now = DateTime.UtcNow.Ticks;
                if (now - lastControl > TimeSpan.TicksPerSecond / 4) {
                    lastControl = now;
                    string control = File.Exists(controlFile) ? File.ReadAllText(controlFile).TrimEnd('\r', '\n') : "";
                    enabled = control == token || control == "ENABLE_MANAGED_FACING_02_VERIFIED";
                }
                observe(pawn, enabled ? 2 : 0, 0);
                if (!enabled) { ReleaseBackwardStop();return; }
                object state = Read(input, "StateComp");
                object skill = Read(input, "SkillComponent");
                object movement = Read(input, "MoveComp");
                int missing = (state == null ? 1 : 0) | (skill == null ? 2 : 0) | (movement == null ? 4 : 0);
                if (missing != 0) { ReleaseBackwardStop();observe(pawn, 100 + missing, 0); return; }
                int moveState = Convert.ToInt32(Call(state, "get_MoveState"));
                // MoveVectorCache is refreshed from the game's axes; MoveDirectionCache can retain a released direction.
                object move = Call(input, "GetMoveVectorCache");
                object direct = Call(actor, "get_InputDirectProxy");
                float forward = Convert.ToSingle(Member(move, "X")), right = Convert.ToSingle(Member(move, "Y"));
                float worldX = Convert.ToSingle(Member(direct, "X")), worldY = Convert.ToSingle(Member(direct, "Y"));
                bool hasMoveInput = Math.Abs(forward) > 0.0001f || Math.Abs(right) > 0.0001f;
                bool sprint = moveState == ECharMoveState.Sprint || moveState == ECharMoveState.SprintStop;
                if (sprint) sprintStopGraceUntil = now + TimeSpan.TicksPerMillisecond * 400;
                else if (hasMoveInput) sprintStopGraceUntil = 0;
                bool inSprintGrace = !hasMoveInput && !sprint && now < sprintStopGraceUntil;
                int position = Convert.ToInt32(Call(state, "get_PositionState"));
                if (derivedActor && position != ECharPositionState.MechAllTerrain) return;
                int gate = (CapabilityCompatibility.LocalInput(Read(input,CapabilityCompatibility.InputSpaceField)) ? 1 : 0) |
                    ((bool)Read(input, "InCameraFollowInput") ? 2 : 0) |
                    ((bool)Call(input, "IsActorRelativeMove") ? 4 : 0) |
                    ((bool)Call(movement, "get_LockedRotation") ? 8 : 0) |
                    (Call(skill, "get_CurrentSkill") != null ? 16 : 0) |
                    (position != ECharPositionState.Ground ? 32 : 0) |
                    ((moveState == ECharMoveState.SprintStop || inSprintGrace) ? 256 : 0);
                int direction = Convert.ToInt32(Call(state, "get_DirectionState"));
                gate |= direction == ECharDirectionState.LockDirection ? 64 : direction == ECharDirectionState.AimDirection ? 128 : 0;
                observe(pawn, 200 + gate, 0);
                bool allowed = gate == 0;
                bool hoverMove = ECharMoveState.HoverMovement(moveState);
                bool hoverStop = moveState == ECharMoveState.MechHoverMoveStop;
                bool facing = direction == ECharDirectionState.FaceDirection;
                bool hover = position == ECharPositionState.MechAllTerrain && facing && gate == 32 &&
                    Math.Abs(forward) <= 1.01f && Math.Abs(right) <= 1.01f &&
                    (hoverMove || (!hasMoveInput && hoverStop));
                // Keep the last verified reverse heading across axis release and the stop animation.
                // An unrelated idle frame must never acquire the heading.
                bool stopping = hover && !hasMoveInput && continuing && reversePawn == pawn &&
                    now >= reverseTick && now - reverseTick <= 100 * TimeSpan.TicksPerMillisecond &&
                    (!released || hoverStop || (bool)Read(movement, "IsMoving"));
                hover = hover && (hasMoveInput || stopping);
                int word = query(pawn, hover ? 2 : allowed ? 1 : 0, forward, right, worldX, worldY);
                if((word&262144)!=0)RememberFacingOffsetOwner(input,actor,movement,state,pawn);
                UpdateBackwardStop(input,movement,state,allowed&&(word&65536)!=0,forward,right);
                bool originalFollow = allowed && (word & 65536) != 0;
                bool trial = (word & 524288) != 0 && (hover || (originalFollow && facing && hasMoveInput &&
                    (moveState == ECharMoveState.Walk || moveState == ECharMoveState.Run)));
                if (!originalFollow && !trial) return;
                float yaw = (word & 65535) * 0.01f - 180.0f;
                if (trial && stopping) yaw = reverseYaw;
                else if (trial) {
                    float projected;
                    try { trial = TryCameraYaw(input, out projected); }
                    catch (TargetInvocationException) { trial = false; projected = 0; }
                    catch (MissingMemberException) { projectionUnavailable = true; trial = false; projected = 0; }
                    if (trial) yaw = projected;
                    else {
                        observe(pawn, 3202, 0);
                        if (!originalFollow) return;
                    }
                }
                setter.Invoke(actor, new object[] { 0.0f, yaw, 0.0f });
                object rotator = Read(actor, "InputRotatorInternal");
                float actual = (float)Read(rotator, "Yaw");
                int kind = Convert.ToInt32(Read(actor, "NewestInputFacingType"));
                if (float.IsNaN(actual) || float.IsInfinity(actual) || Math.Abs(Math.IEEERemainder(actual - yaw, 360.0)) > 0.02 || kind != 1)
                    throw new InvalidOperationException("Facing readback mismatch");
                if (trial && hover && (stopping || forward < -0.0001f)) {
                    reverseInput = input;
                    reversePawn = pawn;
                    reverseTick = now;
                    reverseYaw = actual;
                    released = stopping;
                }
                if (trial) observe(pawn, stopping ? 3203 : hover ? 3201 : 3200, 0);
                if (trial && hover && (word & 1048576) != 0) observe(pawn, 3204, 0);
                observe(pawn, 1, 0);
            } catch (IOException) {
                enabled = false;ReleaseBackwardStop();
            } catch {
                faulted = true;ReleaseBackwardStop();
                try { observe(pawn, 0, 1); } catch { }
            } finally {
                reentered = false;
            }
        }
    }
}
