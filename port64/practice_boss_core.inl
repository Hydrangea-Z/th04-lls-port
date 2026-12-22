void State::update_practice_boss(stage::Background* background,std::uint16_t damage) {
    practice_boss_warmup_=true;practice_boss_damage_=damage;
    try {
        update(pc98_input::Snapshot{},false,background ? background->last_delta() : 0,background);
    } catch(...) {
        practice_boss_warmup_=false;practice_boss_damage_=0;
        throw;
    }
    practice_boss_warmup_=false;practice_boss_damage_=0;
}

void State::clear_practice_boss_transients(bool clear_orange_salvo) {
    // Template/special-motion state belongs to the active attack. In particular
    // later phases can fire without initializing every field in their first tick.
    auto bullets=bullets_.snapshot();
    // Orange creates the p2 opening salvo during the p1→p2 update itself.
    if(clear_orange_salvo || !(orange_active_ && boss_snapshot().phase==2))bullets.entities={};
    bullets.pellet_visible={};
    bullets.clear_time=bullets.zap_frame=0;bullets.slowdown=1;
    bullets.player_hit=false;bullets.bonus=0;
    bullets_=bullet::System(bullets);
    bullet_render_clear_=bullet_render_zap_=0;life_.set_clear_time(0);
    auto gathers=gathers_.snapshot();gathers.entities={};gathers_=gather::System(gathers);
    auto sparks=sparks_.snapshot();
    for(auto& spark:sparks.entities)spark.flag=0;
    sparks_=spark::System(sparks);
    circles_=circle::System({{},life_.state().circle_color});
    point_numbers_=pointnum::System{};
    enemies_=enemy::System{};enemy_events_.clear();bullet_events_.clear();
    thick_lasers_.set_player_hit(0);
    if(gengetsu_)gengetsu_->set_player_hit(0);
    if(marisa_active_)marisa_->set_player_hit(0);
    if(reimu_active_)reimu_->set_player_hit(0);
    if(elly_active_)elly_->set_player_hit(0);
}

void State::finish_clean_boss_start() {
    clear_practice_boss_transients(true);
    contacts_.clear();
    // Drop live objects, not the patterns' templates and movement state.
    auto lasers=thick_lasers_.snapshot();
    for(auto& beam:lasers.beams)beam.flag=0;
    thick_lasers_=laser::System(lasers);
    if(gengetsu_)gengetsu_->clear_practice_lasers();
    if(kurumi_active_)kurumi_->clear_practice_rays();
    if(reimu_active_)reimu_->clear_practice_orbs();
    if(elly_active_)elly_->clear_practice_scythe();
    if(yuuka6_active_) {
        auto entities=yuuka6_entities_.snapshot();
        for(auto& slot:entities.slots)slot.flag=0;
        entities.player_hit=0;yuuka6_entities_=yuuka6::Entities(entities);
    }
    // Rebuild the cached foreground once without consuming any actor tick or
    // advancing render-owned state (flash, explosion age, or wave angle).
    const auto frame=std::uint16_t(frames_ ? frames_-1 : 0);
    if(gengetsu_)gengetsu_->prepare_render(frame,0,false);
    else if(yuuka5_active_)yuuka5_->prepare_render(frame,thick_lasers_,false);
    else if(yuuka6_active_)yuuka6_foreground_.prepare_render(*yuuka6_,frame,thick_lasers_,yuuka6_entities_,false);
    else if(reimu_active_)reimu_->prepare_render(frame,false);
    else if(elly_active_)elly_->prepare_render(frame,false);
    else if(kurumi_active_)kurumi_->prepare_render(frame,false);
    // Keep Marisa's four deployed bits for the variants built around them.
}

PracticeBossStatus State::practice_boss_tick(const practice::Target& target,bool timedown,
    stage::Background* background,bool clean_start) {
    using Status=PracticeBossStatus;
    using practice::Boss;
    if(!practice_entry_ || target.kind!=practice::TargetKind::boss || target.stage!=stage_id_ ||
       !practice::find_target(target,unsigned(playchar_)) || (timedown && !practice::timedown_supported(target)))
        return Status::wrong;
    if(!boss_active()) {
        // The frontend still owns the actual stage/dialogue gate and assets.
        if(!background || !stage_)return Status::wrong;
        update_practice_boss(background,0);
        return Status::advancing;
    }

    const auto actor=Boss(target.boss);
    const auto phase=boss_snapshot().phase;
    const bool preceding_mugetsu=actor==Boss::gengetsu && mugetsu_active();
    if(preceding_mugetsu && extra_post_dialog_blocked_)return Status::dialogue;
    if(extra_handoff_resumed_) {
        update_practice_boss(background,0);
        return Status::advancing;
    }
    if(!preceding_mugetsu && phase>target.phase)return Status::wrong;

    const auto& boss=boss_snapshot();
    // Orange's phase-2 salvo is produced by phase 1 itself. Give the
    // player the entire 32-tick wind-up instead of already emitted rings.
    if(clean_start && orange_active_ && target.phase==2 && !target.attack && phase==1) {
        finish_clean_boss_start();return Status::reached;
    }
    int cutoff=boss.hp;
    if(preceding_mugetsu) {
        // Only Mugetsu's legitimate vulnerable phases can be damaged. The
        // original defeat actor and blocked second dialogue run afterwards.
        if(phase==2 || phase==6)cutoff=boss.end_hp;
    } else if(phase==target.phase) {
        unsigned variant=0;
        if(elly_active_ && phase==3)variant=elly_->snapshot().pattern_group;
        if(marisa_active_ && phase==2)variant=marisa_->snapshot().variant;
        if(variant>target.variant)return Status::wrong;
        if(variant<target.variant) {
            if(elly_active_) {
                constexpr int groups[]{4700,3300,2100,700};
                cutoff=groups[variant];
            } else if(marisa_->snapshot().alive==4) {
                // Preserve the naturally deployed bits and use the ordinary
                // body hit callback, which divides damage by their count + 1.
                constexpr int variants[]{4500,2500,1000};
                cutoff=variants[variant];
            }
        } else {
            if(practice::enraged_start(target)) {
                if(clean_start) {
                    // Native wind-up boundaries. No clocks are assigned: the
                    // player can move through the original lead-in and firing.
                    constexpr int lead=32;
                    const bool windup=orange_active_ ? boss.mode==1 && boss.phase_frame>=320-lead :
                        yuuka5_active_ ? boss.phase_frame>=32 :
                        mugetsu_active() ? (phase==2 ? mugetsu_->snapshot().cycle==32 && boss.mode!=255 :
                            boss.phase_frame>=3000-lead) :
                        gengetsu_active() && (phase==8 ? boss.phase_frame>=3001-lead :
                            boss.patterns_or_bonus==17 && boss.mode==255 && boss.phase_frame>=64-lead);
                    if(windup) {finish_clean_boss_start();return Status::reached;}
                }
                // v5 recordings must retain the original emission boundary
                // and the active hazards that were present at that boundary.
                const bool ready=!clean_start && (orange_active_ ? boss.mode==1 && boss.phase_frame>=320 && frames_%4==0 :
                    yuuka5_active_ ? boss.phase_frame>=192 && frames_%2!=0 :
                    mugetsu_active() ? ((phase==2 ? mugetsu_->snapshot().cycle>=32 && boss.mode!=255 &&
                        boss.phase_frame>24 && boss.phase_frame<144 : boss.phase_frame>=3000) && frames_%8==0) :
                    gengetsu_active() && (phase==8 ? boss.phase_frame>=3001 && frames_%4==0 :
                        boss.patterns_or_bonus>=18 && boss.mode!=255 && boss.phase_frame<144 && frames_%8==0));
                if(ready) {
                    bullets_.set_player_hit(false);
                    thick_lasers_.set_player_hit(0);
                    if(gengetsu_)gengetsu_->set_player_hit(0);
                    return Status::reached;
                }
            }
            const bool late=!timedown || (mugetsu_ ?
                (phase==2 ? mugetsu_->snapshot().cycle>=32 : boss.phase_frame>=3000) :
                (phase==8 ? boss.phase_frame>=3001 : boss.patterns_or_bonus>=18));
            // Yuuka II's final rotation can advance the clock both as the
            // prior mode ends and on the dispatch tick. Graphical attacks
            // initialize later in the local clock.
            const auto first_tick_limit=yuuka6_active_ ? 2 : 1;
            const bool attack_ready=!target.attack || (boss.mode==unsigned(target.attack-1) && boss.phase_frame<=first_tick_limit);
            if(!practice::enraged_start(target) && late && attack_ready && frames_>=target.frame) {
                if(clean_start)finish_clean_boss_start();
                else clear_practice_boss_transients(target.attack!=0);
                return Status::reached;
            }
        }
    } else {
        // Drive the same damage/HP gates as real shots. Entrance clocks,
        // movement, disappearance, gather setup, and lasers remain actor-owned.
        bool hp_gate=false;
        switch(actor) {
        case Boss::orange:hp_gate=phase==2 || phase==3;break;
        case Boss::kurumi:hp_gate=phase>=2 && phase<=4;break;
        case Boss::elly:case Boss::marisa:break;
        case Boss::reimu:hp_gate=phase==2 || phase==4 || phase==6 || phase==8 || phase==9;break;
        case Boss::yuuka5:hp_gate=phase==2 || phase==4 || phase==5 || phase==7 || phase==8 ||
                                     phase==10 || phase==11 || phase==14;break;
        case Boss::yuuka6:hp_gate=phase==2 || phase==4 || phase==8 || phase==12 || phase==14;break;
        case Boss::mugetsu:hp_gate=phase==2;break;
        case Boss::gengetsu:hp_gate=(phase>=2 && phase<=5) || phase==7;break;
        }
        if(hp_gate)cutoff=boss.end_hp;
    }
    const int divisor=marisa_active_ ? int(marisa_->snapshot().alive)+1 : 1;
    const auto damage=std::uint16_t(std::clamp((int(boss.hp)-cutoff)*divisor,0,255));
    update_practice_boss(background,damage);
    return extra_post_dialog_blocked_ ? Status::dialogue : Status::advancing;
}
