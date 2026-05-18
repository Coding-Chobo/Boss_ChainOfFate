#include "ShijuBoss.h"

#include "../Data/ShijuBossDataAsset.h"
#include "ShijuArrowProjectile.h"
#include "ShijuQArea.h"

#include "AIController.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"
#include "TimerManager.h"

AShijuBoss::AShijuBoss()
{
    PrimaryActorTick.bCanEverTick = true;

    CurrentTarget = nullptr;
    ArrowSpawnSocketName = TEXT("BowEmitterSocket");

    CurrentPhase = 0;
    bPhase3Entered = false;

    LastBasicArrowTime = -1000.f;
    LastPiercingShotTime = -1000.f;
    LastQTime = -1000.f;
    LastRTime = -1000.f;

    bAttackInProgress = false;
    CachedQTargetLocation = FVector::ZeroVector;

    PendingProjectileClass = nullptr;
    PendingProjectileDamage = 0.f;
    PendingProjectileSpeed = 0.f;
    bPiercingProjectilePending = false;

    ActiveQWarningArea = nullptr;

    bRSkillActive = false;
    RShotsFiredThisCast = 0;

    CurrentTimeMarkStack = 0;
    SavedHPAtFirstMark = 0.f;
    bBellPassiveCoolingDown = false;
}

void AShijuBoss::BeginPlay()
{
    Super::BeginPlay();

    if (UShijuBossDataAsset* Data = GetShijuData())
    {
        if (GetCharacterMovement())
        {
            GetCharacterMovement()->MaxWalkSpeed = Data->WalkSpeed;
        }
    }

    if (USkeletalMeshComponent* MeshComp = GetMesh())
    {
        if (UAnimInstance* AnimInstance = MeshComp->GetAnimInstance())
        {
            AnimInstance->OnPlayMontageNotifyBegin.AddDynamic(this, &AShijuBoss::HandleMontageNotifyBegin);
        }
    }

    UpdatePhaseByHP();
}

void AShijuBoss::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);

    UpdatePhaseByHP();
}

void AShijuBoss::SetCurrentTarget(AActor* InTarget)
{
    CurrentTarget = InTarget;
}

AActor* AShijuBoss::GetCurrentTarget() const
{
    return CurrentTarget;
}

UShijuBossDataAsset* AShijuBoss::GetShijuData() const
{
    return Cast<UShijuBossDataAsset>(GetBossData());
}

bool AShijuBoss::CanUseBasicArrow() const
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || !GetWorld())
    {
        return false;
    }

    return (GetWorld()->GetTimeSeconds() - LastBasicArrowTime) >= Data->BasicArrowCooldown;
}

bool AShijuBoss::CanUsePiercingShot() const
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || !GetWorld())
    {
        return false;
    }

    return (GetWorld()->GetTimeSeconds() - LastPiercingShotTime) >= Data->PiercingShotCooldown;
}

bool AShijuBoss::CanUseQ() const
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || !GetWorld())
    {
        return false;
    }

    return (GetWorld()->GetTimeSeconds() - LastQTime) >= Data->QCooldown;
}

bool AShijuBoss::CanUseR() const
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || !GetWorld())
    {
        return false;
    }

    return (GetWorld()->GetTimeSeconds() - LastRTime) >= Data->RCooldown;
}

void AShijuBoss::FaceTarget()
{
    if (!CurrentTarget)
    {
        return;
    }

    const FVector MyLocation = GetActorLocation();
    const FVector TargetLocation = CurrentTarget->GetActorLocation();
    const FRotator LookAtRot = UKismetMathLibrary::FindLookAtRotation(MyLocation, TargetLocation);

    SetActorRotation(FRotator(0.f, LookAtRot.Yaw, 0.f));
}

bool AShijuBoss::IsAttackInProgress() const
{
    return bAttackInProgress;
}

void AShijuBoss::EndAttack()
{
    bAttackInProgress = false;
    bPiercingProjectilePending = false;
}

void AShijuBoss::DebugApplyDamageToSelf(float DamageAmount)
{
    UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Shiju Debug] DataAsset is null"));
        return;
    }

    if (DamageAmount <= 0.f)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Shiju Debug] DamageAmount must be positive"));
        return;
    }

    CurrentHP = FMath::Clamp(CurrentHP - DamageAmount, 0.f, Data->MaxHP);

    UE_LOG(
        LogTemp,
        Warning,
        TEXT("[Shiju Debug] Damage = %.2f, HP = %.2f / %.2f"),
        DamageAmount,
        CurrentHP,
        Data->MaxHP
    );

    UpdatePhaseByHP();
}

void AShijuBoss::HandleMontageNotifyBegin(FName NotifyName, const FBranchingPointNotifyPayload& BranchingPointNotifyPayload)
{
    UE_LOG(LogTemp, Warning, TEXT("[Shiju Notify] %s"), *NotifyName.ToString());

    if (NotifyName == TEXT("P_Fire"))
    {
        FirePendingPiercingShot();
        return;
    }

    if (NotifyName == TEXT("R_Fire"))
    {
        if (!bRSkillActive)
        {
            return;
        }

        FireRArrowOnce();
        return;
    }
}

bool AShijuBoss::ResolveQGroundTargetLocation(FVector& OutGroundLocation) const
{
    if (!CurrentTarget || !GetWorld())
    {
        return false;
    }

    const FVector TargetLocation = CurrentTarget->GetActorLocation();
    const FVector Start = TargetLocation + FVector(0.f, 0.f, 200.f);
    const FVector End = TargetLocation - FVector(0.f, 0.f, 3000.f);

    FHitResult HitResult;
    FCollisionQueryParams Params(SCENE_QUERY_STAT(ShijuQGroundTrace), false);
    Params.AddIgnoredActor(this);
    Params.AddIgnoredActor(CurrentTarget);

    const bool bHit = GetWorld()->LineTraceSingleByChannel(
        HitResult,
        Start,
        End,
        ECC_Visibility,
        Params
    );

    if (bHit)
    {
        OutGroundLocation = HitResult.ImpactPoint + FVector(0.f, 0.f, 2.f);
        return true;
    }

    OutGroundLocation = TargetLocation;
    OutGroundLocation.Z = GetActorLocation().Z;
    return false;
}

TSubclassOf<AShijuArrowProjectile> AShijuBoss::GetBasicProjectileClass() const
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        return nullptr;
    }

    if (Data->BasicArrowProjectileClass)
    {
        return Data->BasicArrowProjectileClass;
    }

    return Data->ArrowProjectileClass;
}

TSubclassOf<AShijuArrowProjectile> AShijuBoss::GetPiercingProjectileClass() const
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        return nullptr;
    }

    if (Data->PiercingProjectileClass)
    {
        return Data->PiercingProjectileClass;
    }

    if (Data->BasicArrowProjectileClass)
    {
        return Data->BasicArrowProjectileClass;
    }

    return Data->ArrowProjectileClass;
}

TSubclassOf<AShijuArrowProjectile> AShijuBoss::GetQProjectileClass() const
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        return nullptr;
    }

    if (Data->QProjectileClass)
    {
        return Data->QProjectileClass;
    }

    if (Data->BasicArrowProjectileClass)
    {
        return Data->BasicArrowProjectileClass;
    }

    return Data->ArrowProjectileClass;
}

TSubclassOf<AShijuArrowProjectile> AShijuBoss::GetRProjectileClass() const
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        return nullptr;
    }

    if (Data->RProjectileClass)
    {
        return Data->RProjectileClass;
    }

    if (Data->PiercingProjectileClass)
    {
        return Data->PiercingProjectileClass;
    }

    if (Data->BasicArrowProjectileClass)
    {
        return Data->BasicArrowProjectileClass;
    }

    return Data->ArrowProjectileClass;
}

AShijuArrowProjectile* AShijuBoss::SpawnProjectileTowardsCurrentTarget(
    TSubclassOf<AShijuArrowProjectile> InProjectileClass,
    float InDamage,
    float InSpeed
)
{
    if (!InProjectileClass)
    {
        return nullptr;
    }

    FVector SpawnLocation = GetActorLocation() + GetActorForwardVector() * 120.f + FVector(0.f, 0.f, 60.f);
    FRotator SpawnRotation = GetActorRotation();

    if (USkeletalMeshComponent* SkelMesh = GetMesh())
    {
        if (SkelMesh->DoesSocketExist(ArrowSpawnSocketName))
        {
            SpawnLocation = SkelMesh->GetSocketLocation(ArrowSpawnSocketName);
            SpawnRotation = SkelMesh->GetSocketRotation(ArrowSpawnSocketName);
        }
    }

    if (CurrentTarget)
    {
        const FVector AimLocation = CurrentTarget->GetActorLocation() + FVector(0.f, 0.f, 60.f);
        SpawnRotation = UKismetMathLibrary::FindLookAtRotation(SpawnLocation, AimLocation);
    }

    SpawnLocation += SpawnRotation.Vector() * 120.f;

    FActorSpawnParameters SpawnParams;
    SpawnParams.Owner = this;
    SpawnParams.Instigator = this;
    SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    AShijuArrowProjectile* Arrow = GetWorld()->SpawnActor<AShijuArrowProjectile>(
        InProjectileClass,
        SpawnLocation,
        SpawnRotation,
        SpawnParams
    );

    if (Arrow)
    {
        Arrow->InitProjectile(InDamage, this, InSpeed);
    }

    return Arrow;
}

void AShijuBoss::QueueProjectileSpawn(TSubclassOf<AShijuArrowProjectile> InProjectileClass, float InDamage, float InSpeed, float Delay)
{
    if (!GetWorld() || !InProjectileClass)
    {
        return;
    }

    PendingProjectileClass = InProjectileClass;
    PendingProjectileDamage = InDamage;
    PendingProjectileSpeed = InSpeed;

    FTimerHandle SpawnHandle;
    GetWorldTimerManager().SetTimer(
        SpawnHandle,
        this,
        &AShijuBoss::SpawnQueuedProjectile,
        Delay,
        false
    );
}

void AShijuBoss::SpawnQueuedProjectile()
{
    if (!PendingProjectileClass)
    {
        return;
    }

    SpawnProjectileTowardsCurrentTarget(PendingProjectileClass, PendingProjectileDamage, PendingProjectileSpeed);

    PendingProjectileClass = nullptr;
    PendingProjectileDamage = 0.f;
    PendingProjectileSpeed = 0.f;
}

bool AShijuBoss::PerformBasicArrowAttack()
{
    UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || !CurrentTarget || bAttackInProgress || !CanUseBasicArrow())
    {
        return false;
    }

    bAttackInProgress = true;
    FaceTarget();

    if (AAIController* AIController = Cast<AAIController>(GetController()))
    {
        AIController->StopMovement();
    }

    float AttackLockTime = 0.5f;

    if (Data->BasicArrowMontage)
    {
        const float PlayedLength = PlayAnimMontage(Data->BasicArrowMontage);
        if (PlayedLength > 0.f)
        {
            AttackLockTime = PlayedLength;
        }
    }

    QueueProjectileSpawn(GetBasicProjectileClass(), Data->BasicArrowDamage, Data->ArrowSpeed, 0.15f);

    FTimerHandle AttackEndHandle;
    GetWorldTimerManager().SetTimer(
        AttackEndHandle,
        this,
        &AShijuBoss::EndAttack,
        AttackLockTime,
        false
    );

    LastBasicArrowTime = GetWorld()->GetTimeSeconds();
    return true;
}

bool AShijuBoss::PerformPiercingShot()
{
    UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || !CurrentTarget || bAttackInProgress || !CanUsePiercingShot())
    {
        return false;
    }

    bAttackInProgress = true;
    FaceTarget();

    if (AAIController* AIController = Cast<AAIController>(GetController()))
    {
        AIController->StopMovement();
    }

    float AttackLockTime = Data->PiercingChargeTime;

    if (Data->PiercingShotMontage)
    {
        const float PlayedLength = PlayAnimMontage(Data->PiercingShotMontage);
        if (PlayedLength > 0.f)
        {
            AttackLockTime = PlayedLength;
        }
    }

    // 실제 발사는 타이머가 아니라 Notify에서 한다.
    PendingProjectileClass = GetPiercingProjectileClass();
    PendingProjectileDamage = Data->PiercingArrowDamage;
    PendingProjectileSpeed = Data->PiercingProjectileSpeed;
    bPiercingProjectilePending = true;

    FTimerHandle AttackEndHandle;
    GetWorldTimerManager().SetTimer(
        AttackEndHandle,
        this,
        &AShijuBoss::EndAttack,
        AttackLockTime,
        false
    );

    LastPiercingShotTime = GetWorld()->GetTimeSeconds();

    UE_LOG(LogTemp, Log, TEXT("[Shiju] PiercingShot Start"));
    return true;
}

bool AShijuBoss::PerformQTimeRain()
{
    UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || !CurrentTarget || bAttackInProgress || !CanUseQ())
    {
        return false;
    }

    FVector GroundTargetLocation = FVector::ZeroVector;
    ResolveQGroundTargetLocation(GroundTargetLocation);
    CachedQTargetLocation = GroundTargetLocation;

    if (!Data->QAreaActorClass)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Shiju] QAreaActorClass is null"));
        return false;
    }

    if (ActiveQWarningArea)
    {
        ActiveQWarningArea->Destroy();
        ActiveQWarningArea = nullptr;
    }

    FActorSpawnParameters SpawnParams;
    SpawnParams.Owner = this;
    SpawnParams.Instigator = this;

    ActiveQWarningArea = GetWorld()->SpawnActor<AShijuQArea>(
        Data->QAreaActorClass,
        CachedQTargetLocation,
        FRotator::ZeroRotator,
        SpawnParams
    );

    if (ActiveQWarningArea)
    {
        ActiveQWarningArea->InitWarning(
            Data->QRadius,
            Data->QDamage,
            Data->QBurnDuration,
            Data->QBurnTickInterval,
            this
        );
    }

    bAttackInProgress = true;
    FaceTarget();

    if (AAIController* AIController = Cast<AAIController>(GetController()))
    {
        AIController->StopMovement();
    }

    float AttackLockTime = Data->QCastDelay + 1.0f;

    if (Data->QMontage)
    {
        const float PlayedLength = PlayAnimMontage(Data->QMontage);
        if (PlayedLength > 0.f)
        {
            AttackLockTime = FMath::Max(AttackLockTime, PlayedLength);
        }
    }

    FTimerHandle ProjectileHandle;
    GetWorldTimerManager().SetTimer(
        ProjectileHandle,
        this,
        &AShijuBoss::SpawnQProjectileArc,
        Data->QCastDelay,
        false
    );

    FTimerHandle EndHandle;
    GetWorldTimerManager().SetTimer(
        EndHandle,
        this,
        &AShijuBoss::EndAttack,
        AttackLockTime,
        false
    );

    LastQTime = GetWorld()->GetTimeSeconds();
    return true;
}

void AShijuBoss::SpawnQProjectileArc()
{
    UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        return;
    }

    TSubclassOf<AShijuArrowProjectile> QProjectileClass = GetQProjectileClass();
    if (!QProjectileClass)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Shiju] QProjectileClass is null"));
        return;
    }

    FVector SpawnLocation = GetActorLocation() + GetActorForwardVector() * 120.f + FVector(0.f, 0.f, 60.f);
    FRotator SpawnRotation = GetActorRotation();

    if (USkeletalMeshComponent* SkelMesh = GetMesh())
    {
        if (SkelMesh->DoesSocketExist(ArrowSpawnSocketName))
        {
            SpawnLocation = SkelMesh->GetSocketLocation(ArrowSpawnSocketName);
            SpawnRotation = SkelMesh->GetSocketRotation(ArrowSpawnSocketName);
        }
    }

    SpawnLocation += SpawnRotation.Vector() * 120.f;

    FActorSpawnParameters SpawnParams;
    SpawnParams.Owner = this;
    SpawnParams.Instigator = this;
    SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    AShijuArrowProjectile* Arrow = GetWorld()->SpawnActor<AShijuArrowProjectile>(
        QProjectileClass,
        SpawnLocation,
        SpawnRotation,
        SpawnParams
    );

    if (!Arrow)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Shiju] Failed to spawn Q projectile"));
        return;
    }

    Arrow->InitProjectile(0.f, this, Data->ArrowSpeed);
    Arrow->InitQProjectile(ActiveQWarningArea);

    UProjectileMovementComponent* ProjectileMove = Arrow->GetProjectileMovementComponent();
    if (!ProjectileMove)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Shiju] Q projectile has no ProjectileMovementComponent"));
        return;
    }

    const FVector Start = SpawnLocation;
    const FVector End = CachedQTargetLocation;
    const float GravityZ = FMath::Abs(GetWorld()->GetGravityZ() * ProjectileMove->ProjectileGravityScale);

    if (GravityZ <= KINDA_SMALL_NUMBER)
    {
        const FVector Dir = (End - Start).GetSafeNormal();
        ProjectileMove->Velocity = Dir * Data->ArrowSpeed;
        return;
    }

    const float ApexZ = FMath::Max(Start.Z, End.Z) + Data->QArcHeight;
    const float UpDistance = FMath::Max(1.f, ApexZ - Start.Z);
    const float DownDistance = FMath::Max(1.f, ApexZ - End.Z);

    const float TimeUp = FMath::Sqrt((2.f * UpDistance) / GravityZ);
    const float TimeDown = FMath::Sqrt((2.f * DownDistance) / GravityZ);
    const float TotalTime = FMath::Max(0.05f, TimeUp + TimeDown);

    const FVector FlatDelta(End.X - Start.X, End.Y - Start.Y, 0.f);

    FVector LaunchVelocity = FVector::ZeroVector;
    LaunchVelocity.X = FlatDelta.X / TotalTime;
    LaunchVelocity.Y = FlatDelta.Y / TotalTime;
    LaunchVelocity.Z = GravityZ * TimeUp;

    ProjectileMove->Velocity = LaunchVelocity;
}

bool AShijuBoss::PerformRSkill()
{
    UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || !CurrentTarget || bAttackInProgress || !CanUseR())
    {
        return false;
    }

    if (!Data->RMontage)
    {
        UE_LOG(LogTemp, Warning, TEXT("[Shiju] RMontage is null"));
        return false;
    }

    bAttackInProgress = true;
    bRSkillActive = true;
    RShotsFiredThisCast = 0;

    FaceTarget();

    if (AAIController* AIController = Cast<AAIController>(GetController()))
    {
        AIController->StopMovement();
    }

    float AttackLockTime = Data->RStartDelay + (Data->RFireInterval * FMath::Max(0, Data->RArrowCount - 1)) + 0.3f;

    const float PlayedLength = PlayAnimMontage(Data->RMontage);
    if (PlayedLength > 0.f)
    {
        AttackLockTime = FMath::Max(AttackLockTime, PlayedLength);
    }

    FTimerHandle AttackEndHandle;
    GetWorldTimerManager().SetTimer(
        AttackEndHandle,
        this,
        &AShijuBoss::EndAttack,
        AttackLockTime,
        false
    );

    LastRTime = GetWorld()->GetTimeSeconds();
    return true;
}

void AShijuBoss::FireRArrowOnce()
{
    UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        return;
    }

    SpawnProjectileTowardsCurrentTarget(
        GetRProjectileClass(),
        Data->RArrowDamage,
        Data->RProjectileSpeed
    );

    ++RShotsFiredThisCast;

    UE_LOG(LogTemp, Warning, TEXT("[Shiju R] Fired Shot %d"), RShotsFiredThisCast);
}

void AShijuBoss::RegisterTimeMarkHit()
{
    UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        return;
    }

    if (bBellPassiveCoolingDown)
    {
        return;
    }

    const int32 CurrentMaxMarkStack = GetCurrentMaxTimeMarkStack();

    if (CurrentTimeMarkStack <= 0)
    {
        SavedHPAtFirstMark = CurrentHP;
    }

    CurrentTimeMarkStack = FMath::Clamp(CurrentTimeMarkStack + 1, 0, CurrentMaxMarkStack);

    GetWorldTimerManager().ClearTimer(TimeMarkResetTimerHandle);
    GetWorldTimerManager().SetTimer(
        TimeMarkResetTimerHandle,
        this,
        &AShijuBoss::ResetTimeMarkStack,
        Data->TimeMarkDuration,
        false
    );

    UE_LOG(
        LogTemp,
        Warning,
        TEXT("[Shiju Passive] TimeMark Stack = %d / %d"),
        CurrentTimeMarkStack,
        CurrentMaxMarkStack
    );

    if (CurrentTimeMarkStack >= CurrentMaxMarkStack)
    {
        TriggerBellPassive();
    }
}

void AShijuBoss::ResetTimeMarkStack()
{
    CurrentTimeMarkStack = 0;
    SavedHPAtFirstMark = 0.f;
    GetWorldTimerManager().ClearTimer(TimeMarkResetTimerHandle);

    UE_LOG(LogTemp, Warning, TEXT("[Shiju Passive] TimeMark Reset"));
}

void AShijuBoss::TriggerBellPassive()
{
    UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        return;
    }

    if (Data->BellTriggerSound)
    {
        UGameplayStatics::PlaySoundAtLocation(this, Data->BellTriggerSound, GetActorLocation());
    }

    CurrentHP = FMath::Clamp(SavedHPAtFirstMark, 0.f, Data->MaxHP);

    UE_LOG(LogTemp, Warning, TEXT("[Shiju Passive] Bell Triggered. HP rewound to %.2f"), CurrentHP);

    ResetTimeMarkStack();

    bBellPassiveCoolingDown = true;
    GetWorldTimerManager().SetTimer(
        BellPassiveCooldownTimerHandle,
        this,
        &AShijuBoss::EndBellPassiveCooldown,
        Data->BellPassiveCooldown,
        false
    );
}

void AShijuBoss::EndBellPassiveCooldown()
{
    bBellPassiveCoolingDown = false;
    UE_LOG(LogTemp, Warning, TEXT("[Shiju Passive] Bell Cooldown End"));
}

void AShijuBoss::UpdatePhaseByHP()
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || Data->MaxHP <= KINDA_SMALL_NUMBER)
    {
        return;
    }

    const float HPRatio = FMath::Clamp(CurrentHP / Data->MaxHP, 0.f, 1.f);

    int32 NewPhase = 1;

    if (HPRatio <= Data->Phase3StartHPRatio)
    {
        NewPhase = 3;
    }
    else if (HPRatio <= Data->Phase2StartHPRatio)
    {
        NewPhase = 2;
    }

    if (CurrentPhase == NewPhase)
    {
        return;
    }

    const int32 OldPhase = CurrentPhase;
    CurrentPhase = NewPhase;

    HandlePhaseChanged(OldPhase, NewPhase);
}

void AShijuBoss::HandlePhaseChanged(int32 OldPhase, int32 NewPhase)
{
    UE_LOG(LogTemp, Warning, TEXT("[Shiju Phase] %d -> %d"), OldPhase, NewPhase);

    if (NewPhase >= 3 && !bPhase3Entered)
    {
        bPhase3Entered = true;
        EnterPhase3();
    }
}

void AShijuBoss::EnterPhase3()
{
    UE_LOG(LogTemp, Warning, TEXT("[Shiju Phase3] Enter Phase 3"));

    ResetTimeMarkStack();
    RemovePhase3Pillars();
}

void AShijuBoss::RemovePhase3Pillars()
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data || Data->Phase3RemovePillarTag.IsNone() || !GetWorld())
    {
        return;
    }

    TArray<AActor*> Pillars;
    UGameplayStatics::GetAllActorsWithTag(GetWorld(), Data->Phase3RemovePillarTag, Pillars);

    for (AActor* Pillar : Pillars)
    {
        if (!Pillar || Pillar == this)
        {
            continue;
        }

        UE_LOG(LogTemp, Warning, TEXT("[Shiju Phase3] Remove Pillar: %s"), *Pillar->GetName());
        Pillar->Destroy();
    }
}

int32 AShijuBoss::GetCurrentMaxTimeMarkStack() const
{
    const UShijuBossDataAsset* Data = GetShijuData();
    if (!Data)
    {
        return 4;
    }

    if (CurrentPhase >= 3)
    {
        return Data->Phase3MaxTimeMarkStack;
    }

    return Data->MaxTimeMarkStack;
}

void AShijuBoss::FirePendingPiercingShot()
{
    if (!bPiercingProjectilePending)
    {
        return;
    }

    bPiercingProjectilePending = false;

    UE_LOG(LogTemp, Log, TEXT("[Shiju] FirePendingPiercingShot"));

    SpawnQueuedProjectile();
}