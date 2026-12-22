#include "stage_session.hpp"
#include "main_state.hpp"
#include "practice_menu.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <iterator>
using namespace th04::portable;
namespace {
template<class T> void out(T v) { std::cout<<+v<<' '; }
void point(motion::Point p) { out(p.x);out(p.y); }
void reset(std::uint32_t seed,unsigned marker,std::uint32_t pending,unsigned clear,unsigned offset,bool print,unsigned repeats=1) {
    player::Movement p;p.update(player::left,false);const auto latch=p.previous_input();
    shot::Snapshot sh;sh.time=marker;sh.reimu_cycle=marker;sh.spark_cycle=marker;
    sh.laser.time=marker*257;sh.laser.style=static_cast<shot::LaserStyle>(marker%5);
    for(auto& e:sh.entities) { e.flag=1;e.age=marker;e.position.current={123,-456}; }
    shot::System shots(sh);enemy::Snapshot es;
    for(auto& e:es.entities) { e.flag=1;e.age=marker;e.position.current={123,-456}; }
    enemy::System enemies(es);bullet::Snapshot bs;bs.clear_time=clear;bs.zap_frame=marker;bs.graze=65535;
    for(auto& e:bs.entities) { e.flag=1;e.age=marker;e.position.current={123,-456}; }
    bullet::System bullets(bs);spark::Snapshot ss;ss.ring_offset=offset;
    for(auto& e:ss.entities) { e.flag=1;e.age=marker;e.center.current={123,-456};e.angle=65535; }
    spark::System sparks(ss);gather::Snapshot gs;
    for(auto& e:gs.entities) { e.flag=1;e.center.current={123,-456}; }
    gs.scratch.center={123,-456};gs.scratch.velocity={123,-456};
    gather::System gathers(gs);circle::Snapshot cs;
    for(auto& e:cs.entities) { e.flag=1;e.center={123,-456}; }
    circle::System circles(cs);item::Pool items;items.add({123,456},item::Type::point);
    pointnum::Snapshot ps;ps.white_cursor=19;ps.yellow_cursor=37;
    ps.alive[0]=53;ps.first_yellow=211;
    for(auto& e:ps.entities) {e.age=marker;e.center={123,-456};e.padding=127;}
    pointnum::System points(ps);
    item::ScoreState awards;awards.power=marker;awards.score_delta=pending;
    awards.stage_point_items_collected=marker;awards.dream_items_collected=marker;awards.dream_score=65535;
    score::Snapshot score;score.delta=pending;score.performance=marker;
    score.digits.fill(marker);score.hiscore.fill(static_cast<std::uint8_t>(marker+1));
    randring::SharedRandomRing random;item::EnemyDropSequence drops(255);rng::Lcg32 process(seed);
    for(unsigned stage=0;stage<repeats;++stage) session::initialize_actors({p,shots,enemies,bullets,sparks,gathers,circles,items,points,awards,score,random,drops},[&]{return process.next_byte();});
    if(p.previous_input()!=latch || awards.score_delta!=pending || awards.power!=marker)
        throw std::runtime_error("stage reset changed process-wide input/score/power");
    if(items.spawned()!=1)
        throw std::runtime_error("stage reset erased the run's cumulative item count");
    const auto& point_state=points.snapshot();
    if(point_state.white_cursor || point_state.yellow_cursor ||
       point_state.alive!=ps.alive || point_state.first_yellow!=ps.first_yellow)
        throw std::runtime_error("stage reset changed point-number list/cursor ownership");
    for(const auto& e:point_state.entities)
        if(e.flag || e.age || e.center.x || e.center.y || e.previous_y || e.width ||
           e.times_two || e.padding || e.decimal!=std::array<std::uint8_t,4>{})
            throw std::runtime_error("stage reset retained inactive point-number bytes");
    if(!print) return;
    point(p.position().current);point(p.position().previous);point(p.position().velocity);
    const auto& s=shots.snapshot();out(s.time);out(s.laser.time);out(unsigned(s.laser.style));out(s.reimu_cycle);out(s.spark_cycle);
    out(bullets.snapshot().clear_time);out(bullets.snapshot().graze);out(bullets.snapshot().zap_frame);out(circles.snapshot().color);
    const auto& g=gathers.snapshot().scratch;point(g.center);point(g.velocity);out(g.radius);out(g.ring_points);out(g.color);out(g.angle_delta);
    out(sparks.snapshot().ring_offset);out(process.state());out(drops.cycle());out(awards.power);
    out(awards.stage_point_items_collected);out(awards.dream_items_collected);out(awards.dream_score);out(awards.score_delta);out(score.delta);out(score.performance);
    for(const auto* digits:{&score.digits,&score.hiscore,&score.hud}) for(auto digit:*digits) out(digit);
    for(const auto& e:sparks.snapshot().entities) out(e.angle);
    for(unsigned i=0;i<256;++i) out(random.next16());
    unsigned alive=0;
    for(const auto& e:s.entities) alive+=e.flag!=0 || e.position.current.x || e.position.current.y;
    for(const auto& e:enemies.snapshot().entities) alive+=e.flag!=0 || e.position.current.x || e.position.current.y;
    for(const auto& e:bullets.snapshot().entities) alive+=e.flag!=0 || e.position.current.x || e.position.current.y;
    for(const auto& e:sparks.snapshot().entities) alive+=e.flag!=0 || e.center.current.x || e.center.current.y;
    for(const auto& e:gathers.snapshot().entities) alive+=e.flag!=0 || e.center.current.x || e.center.current.y;
    for(const auto& e:circles.snapshot().entities) alive+=e.flag!=0 || e.center.x || e.center.y;
    for(const auto& e:items.entities()) alive+=e.flag!=item::Flag::free || e.position.current.x || e.position.current.y;
    std::cout<<alive<<'\n';
}
void check_midboss(unsigned marker) {
    midboss::Snapshot s;s.position.current=s.position.previous={123,-456};s.position.velocity={17,-19};
    s.start_frame=99;s.hp=17;s.sprite=19;s.phase=marker;s.phase_frame=motion::wrap(marker*257);
    s.damaged=marker;s.unused_angle=marker^55;s.active=true;
    s=session::prepare_stage2_midboss(s);
    point(s.position.current);point(s.position.previous);point(s.position.velocity);
    out(s.start_frame);out(s.hp);out(s.sprite);out(s.phase);out(s.phase_frame);out(s.damaged);out(s.unused_angle);std::cout<<s.active<<'\n';
}
stage::Program::Bytes read(const char* name) {
    std::ifstream file(name,std::ios::binary);if(!file) throw std::runtime_error("cannot read stage resource");
    return {std::istreambuf_iterator<char>(file),{}};
}
// A stopped scroll stream can enter Stage3 dialogue before its STD waves end.
// The synthetic resource keeps one wave pending across the real Elly handoff.
void check_stage3_dialog_waves() {
    stage::Program::Bytes standard{0,0,5,0,0,0,0,0,6,0,0,0,0,0,0,
        1,5,0x8f,0x4a,0x06,0xff,0x00,0,2,0,1,0,0xe8,3,0xe8,3,0,0,0,0,0};
    standard[0]=static_cast<std::uint8_t>(standard.size()-2);
    stage::Program schedule(standard);
    if(schedule.stopped()) throw std::runtime_error("Stage3 fixture lacks a pending wave");
    stage::Bytes map(328);map[0]=0x40;map[1]=1;
    for(unsigned row=0;row<5;++row) for(unsigned column=0;column<24;++column)
        map[8+row*64+column*2]=72;
    stage::Background background(map,standard);background.set_speed(0);
    application::State application;
    application.start_normal(application::Playchar::reimu,application::ShotType::a);
    application.advance_main_stage();application.advance_main_stage();
    application.publish_main_resource_stage(2);
    gameplay::State main(application,gameplay::Mode::actor_control);main.load_stage(standard);
    if(!main.stage3_dialog_ready(background))
        throw std::runtime_error("Stage3 dialogue incorrectly waits for STD exhaustion");
    const auto random=application.process_random_state();
    main.update(0,false,false,0,&background);
    if(main.frames()!=0 || random!=application.process_random_state())
        throw std::runtime_error("Stage3 pending dialogue consumed an actor frame or RNG");
    main.start_elly_after_dialog({0,0,0});
    if(!main.boss_active() || main.stage3_dialog_ready(background))
        throw std::runtime_error("Stage3 dialogue did not install its Elly owner");
    for(unsigned i=0;i<3;++i) main.update(0,false,false,0,&background);
    unsigned alive=0;
    for(const auto& entity:main.enemies().snapshot().entities) alive+=entity.flag!=enemy::free;
    if(main.frames()!=3 || alive!=1)
        throw std::runtime_error("Elly activation suppressed the pending STD wave");
    // 0x4A is tile_image_vo(25). An opcode operand is not image74.
    if(background.image_at(48,64)!=25 || background.draw_image_at(48,64)!=0)
        throw std::runtime_error("enemy tile write lost its VRAM operand or background-prefix order");
    main.update(0,false,false,0,&background);
    if(background.draw_image_at(48,64)!=25)
        throw std::runtime_error("enemy tile write did not reach the next background prefix");
    background.set_tile_vram(1000,1000,72);
    if(background.image_at(48,64)!=0)
        throw std::runtime_error("raw tile source72 did not select image0");
}
void check_practice_seek() {
    const auto fixture=[](std::uint16_t first,std::uint16_t second) {
        stage::Program::Bytes standard{0,0,6,0,0,0,0,0,0,7,0,0,0,0,0,4,0,
            1,5,0x8f,0x4a,0x06,0xff,0x00,0};
        for(auto frame:{first,second}) {
            const std::uint8_t wave[]{std::uint8_t(frame),std::uint8_t(frame>>8),1,0,0xe8,3,0xe8,3,0,0,0};
            standard.insert(standard.end(),std::begin(wave),std::end(wave));
        }
        standard.insert(standard.end(),{0,0});
        standard[0]=static_cast<std::uint8_t>(standard.size()-2);
        return standard;
    };
    stage::Bytes map(328);map[0]=0x40;map[1]=1;
    for(unsigned row=0;row<5;++row) for(unsigned column=0;column<24;++column)
        map[8+row*64+column*2]=72;

    const auto waves=fixture(5,600);
    {
        application::State application;
        application.start_practice(0,application::Playchar::reimu,application::ShotType::a);
        gameplay::State main(application);main.load_stage(waves);
        stage::Background background(map,waves);
        main.seek_practice(background,999);
        practice::Settings settings;
        settings.lives=10;settings.bombs=4;settings.power=128;settings.dream=6;
        settings.performance=15;settings.rank_lock=true;settings.score=13345670;
        settings.continues=2;settings.extends=8;settings.misses=27;settings.bombs_used=31;
        settings.point_items=41;settings.graze=903;settings.power_overflow=35;
        const auto process_random=application.process_random_state();
        const auto ring=main.random_ring_bytes();const auto cursor=main.random_cursor();
        unsigned sound_actions=0;
        main.set_sound_sink([&](const sound::Action&) {++sound_actions;});
        main.apply_practice_settings(settings);
        const auto& score=main.score();const auto& board=main.scoreboard();
        const auto& resident=application.resident();
        if(score.remaining_lives!=10 || score.remaining_bombs!=4 || resident.remaining_lives!=10 ||
           resident.remaining_bombs!=4 || resident.credit_lives!=3 || resident.credit_bombs!=2 ||
           main.life().misses!=27 || main.life().bombs_used!=31 || resident.miss_count!=27 || resident.bombs_used!=31 ||
           score.power!=128 || score.power_overflow!=35 || score.dream_items_collected!=6 || score.dream_score!=1000 ||
           score.stage_point_items_collected!=41 || score.total_point_items_collected || main.bullets().snapshot().graze!=903 || resident.graze ||
           board.digits!=score::Digits{2,7,6,5,4,3,3,1} || main.awarded_score_units()!=1334567 ||
           board.extends!=8 || board.lives!=10 || board.performance!=15 || board.minimum!=15 || board.maximum!=15)
            throw std::runtime_error("Practice starting settings did not reach their live owners");
        const auto text=main.hud_text_plane().bytes();
        const auto glyph=[&](unsigned col,unsigned row,unsigned value) {
            const auto at=2u*(row*80u+col);
            return text[at]==0x56u+(value>>7) && text[at+1]==(value&127u);
        };
        if(!glyph(54,6,0xa0) || !glyph(56,6,0xa1) || !glyph(70,6,0xa0) || !glyph(62,11,0xd3) ||
           !glyph(70,13,0xa9) || !glyph(70,15,0xa1) || !glyph(62,17,0xa1) ||
           !glyph(66,19,0xa9) || !glyph(56,22,0x30) || main.player_draws().size()!=3)
            throw std::runtime_error("Practice starting settings did not refresh the HUD/player cache");
        if(sound_actions || main.popup_state().active || main.bullets().snapshot().clear_time ||
           main.life().bombing || main.items().spawned() || main.frames()!=999 || !main.score_events().empty() ||
           application.process_random_state()!=process_random || main.random_ring_bytes()!=ring || main.random_cursor()!=cursor)
            throw std::runtime_error("Practice settings emitted gameplay effects");
        const auto pos=main.player().position().current;
        main.add_item(pos,item::Type::power);
        main.add_item({pos.x,379*16},item::Type::bomb);
        main.add_item(pos,item::Type::one_up);
        main.update(0,false);
        if(main.frames()!=1000 || board.performance!=15 || score.power_overflow!=36 ||
           main.awarded_score_units()!=1335617 || resident.miss_count!=27 || resident.bombs_used!=31 ||
           score.remaining_lives!=11 || board.extends!=8 || !board.delta || !main.item_events().events[1].missed)
            throw std::runtime_error("Practice settings did not feed overflow scoring, rank lock, or resident accounting");
        settings.rank_lock=false;settings.extends=10;settings.performance=11;settings.score=practice::max_starting_score;
        main.apply_practice_settings(settings);
        if(board.digits!=score::Digits{2,9,9,9,9,9,9,99} || main.awarded_score_units()!=99999999 ||
           board.frame_delta || board.delta || score.score_delta || board.minimum!=11 || board.maximum!=24)
            throw std::runtime_error("Practice settings did not replace pending score or unlock rank after pre-roll");
        const auto nine_digits=[&](const char* decimal) {
            const auto& bytes=main.hud_text_plane().bytes();
            for(unsigned i=0;decimal[i];++i) {
                const auto glyph=unsigned(0xa0+decimal[i]-'0');
                const auto at=2u*(6u*80u+54u+2u*i);
                if(bytes[at]!=0x56u+(glyph>>7) || bytes[at+1]!=(glyph&127u))return false;
            }
            return true;
        };
        if(!nine_digits("999999990"))throw std::runtime_error("Practice nine-digit HUD is malformed");
        main.add_item(pos,item::Type::one_up);
        main.update(0,false);
        if(board.performance!=14 || score.remaining_lives!=11 || board.extends!=10)
            throw std::runtime_error("Practice rank unlock did not restore live performance changes");
        settings.score=99'999'990;main.apply_practice_settings(settings);
        main.add_item(pos,item::Type::power);main.update(0,false);
        if(board.digits[0]!=2 || board.digits[7]!=10 || main.awarded_score_units()<=10'000'000 ||
           !nine_digits("100000280"))
            throw std::runtime_error("Practice award did not carry into a ninth digit: high="+
                std::to_string(board.digits[7])+" awarded="+std::to_string(main.awarded_score_units())+
                " rendered="+std::to_string(score::numeric_units(board.digits)));
    }
    stage::Program program(waves);
    program.skip_before(600);
    if(program.cursor()!=1 || program.pending_frame()!=600 || !program.run(599).empty() ||
       program.run(600).size()!=1 || !program.stopped())
        throw std::runtime_error("Practice STD seek lost the target wave or retained an earlier one");

    {
        application::State application;application.start_practice(2,application::Playchar::reimu,application::ShotType::a);
        gameplay::State main(application,gameplay::Mode::actor_control);main.load_stage(waves);
        stage::Background background(map,waves),reference(map,waves);
        for(unsigned i=0;i<600;++i) { reference.begin_frame();reference.update(); }
        const auto process_random=application.process_random_state();
        const auto ring=main.random_ring_bytes();const auto cursor=main.random_cursor();const auto drops=main.drop_cycle();
        main.seek_practice(background,600);
        if(main.frames()!=600 || main.run_statistics().frames || !background.stopped() ||
           background.ring()!=reference.ring() || background.display_line()!=reference.display_line() ||
           background.scroll_line()!=reference.scroll_line() || background.fraction()!=reference.fraction() ||
           background.last_delta()!=reference.last_delta() || background.section_cursor()!=reference.section_cursor())
            throw std::runtime_error("Practice scroll or frame clock differs from the clean background tail");
        if(application.process_random_state()!=process_random || main.random_ring_bytes()!=ring ||
           main.random_cursor()!=cursor || main.drop_cycle()!=drops || main.items().spawned() || main.awarded_score_units())
            throw std::runtime_error("Practice seek consumed RNG, item, or score state");
        for(const auto& entity:main.enemies().snapshot().entities) if(entity.flag!=enemy::free)
            throw std::runtime_error("Practice seek retained a skipped enemy");
        for(const auto& entity:main.bullets().snapshot().entities) if(entity.flag)
            throw std::runtime_error("Practice seek retained a skipped bullet");
        if(!main.stage3_dialog_ready(background))
            throw std::runtime_error("Practice Stage3 dialogue waited for STD exhaustion");
        main.start_elly_after_dialog({});
        main.update(0,false,false,background.last_delta(),&background);
        unsigned alive=0;
        for(const auto& entity:main.enemies().snapshot().entities) alive+=entity.flag!=enemy::free;
        if(main.frames()!=601 || alive!=1)throw std::runtime_error("Practice first tick did not dispatch exactly the target wave");
        main.update(0,false,false,0,&background);
        if(main.stage3_dialog_ready(background) || !main.elly_active())throw std::runtime_error("Practice Stage3 lost Elly after the last wave");
    }
    {
        application::State application;application.start_practice(3,application::Playchar::reimu,application::ShotType::a);
        const auto standard=fixture(5,6000);
        gameplay::State main(application,gameplay::Mode::actor_control);main.load_stage(standard);
        stage::Background background(map,standard);
        const auto scenery=main.seek_practice(background,5600);
        const auto& actor=main.midboss_state();
        if(scenery.carpet.active || scenery.carpet.level!=2 || background.ring()[1][0]!=stage4::carpet_image(2,0) ||
           actor.active || actor.start_frame!=5600 || actor.hp!=1200 || actor.position.current.x!=3840)
            throw std::runtime_error("Practice Stage4 carpet or second midboss preparation differs");
        main.update(0,false,false,background.last_delta(),&background);
        if(!actor.active || actor.phase_frame!=1 || actor.position.current.x!=3776)
            throw std::runtime_error("Practice Stage4 second midboss did not run its original entrance");
    }
    for(const auto id:{4,5}) {
        application::State application;application.start_practice(static_cast<std::uint8_t>(id),application::Playchar::reimu,application::ShotType::a);
        gameplay::State main(application,gameplay::Mode::actor_control);main.load_stage(waves);
        stage::Background background(map,waves);
        const auto scenery=main.seek_practice(background,602);
        if(main.midboss_state().active || main.midboss_state().start_frame!=60000)
            throw std::runtime_error("Practice Stage5/6 did not install the null midboss owner");
        if(id==4) {
            if(!main.stage5_setup() || !main.stage5_dialog_ready(background) || scenery.star_draws.size()!=3 ||
               scenery.stars.centers!=std::array<motion::Subpixel,3>{5248,768,3168})
                throw std::runtime_error("Practice Stage5 setup or star-layer clock differs");
            main.start_yuuka5_after_dialog({});
            if(!main.yuuka5_active())throw std::runtime_error("Practice Stage5 dialogue cannot activate Yuuka");
            practice::Settings settings;
            settings.continues=1;main.apply_practice_settings(settings);
            if(!main.bad_yuuka5_dialog())throw std::runtime_error("Practice Stage5 ignored a prior Continue");
            settings.continues=0;main.apply_practice_settings(settings);
            if(main.bad_yuuka5_dialog())throw std::runtime_error("Practice Stage5 retained a replaced Continue count");
        } else {
            main.begin_stage6_dialog(background);
            main.start_yuuka6_after_dialog({});
            if(!background.streams_released() || !main.yuuka6_active())
                throw std::runtime_error("Practice Stage6 dialogue cannot release streams and activate Yuuka");
        }
    }
}
void check_practice_bosses() {
    using Status=gameplay::PracticeBossStatus;
    using practice::Boss;
    stage::Program::Bytes standard{0,0,5,0,0,0,0,0,6,0,0,0,0,0,0,
        1,5,0xff,0,0,0,0,0,2,0,1,0,0xe8,3,0xe8,3,0,0,0,0,0};
    standard[0]=static_cast<std::uint8_t>(standard.size()-2);
    stage::Bytes map(328);map[0]=0x40;map[1]=1;
    for(unsigned row=0;row<5;++row) for(unsigned col=0;col<24;++col)
        map[8+row*64+col*2]=72;
    const auto check=[](bool ok,const practice::TargetEntry& entry,const char* failure) {
        if(!ok)throw std::runtime_error(std::string(entry.label)+": "+failure);
    };
    unsigned entries=0;
    for(unsigned rank=0;rank<4;++rank) for(unsigned id=0;id<7;++id) for(unsigned ch=0;ch<(id==3 ? 2u : 1u);++ch) {
        for(const auto& e:practice::catalog(id,ch)) {
            const auto& target=e.target;
            if(target.kind!=practice::TargetKind::boss)continue;
            for(unsigned timedown=0;timedown<=unsigned(practice::timedown_supported(target));++timedown) {
                application::State application;
                auto options=application.resident().config;options.rank=std::uint8_t(rank);
                application.apply_options(options);
                application.set_replay_seed(0x4d41494eu+rank);
                application.start_practice(std::uint8_t(id),application::Playchar(ch),application::ShotType::a);
                gameplay::State main(application);main.load_stage(standard);
                stage::Background background(map,standard);
                constexpr unsigned seek[]{5929,6831,7832,12389,5501,4901,10851};
                main.seek_practice(background,seek[id]);
                practice::Settings settings;
                settings.lives=4;settings.bombs=3;settings.score=13345670;settings.graze=903;
                settings.power=128;settings.extends=9;settings.point_items=41;settings.bombs_used=7;settings.misses=9;
                main.apply_practice_settings(settings);
                unsigned sounds=0,handoff=0;
                main.set_sound_sink([&](const sound::Action&) {++sounds;});
                bool started=false;
                Status status=Status::advancing;
                for(unsigned tick=0;tick<15000;++tick) {
                    if(!started) {
                        if(main.stage1_dialog_ready(background)) {main.start_orange_after_dialog();started=true;}
                        if(main.stage2_dialog_ready(background)) {main.start_kurumi_after_dialog({});started=true;}
                        if(main.stage3_dialog_ready(background)) {main.start_elly_after_dialog({});started=true;}
                        if(main.stage4_dialog_ready(background)) {
                            if(ch)main.start_reimu_after_dialog({});else main.start_marisa_after_dialog({});
                            started=true;
                        }
                        if(main.stage5_dialog_ready(background)) {main.start_yuuka5_after_dialog({});started=true;}
                        if(main.stage6_dialog_ready(background)) {
                            main.begin_stage6_dialog(background);main.start_yuuka6_after_dialog({});started=true;
                        }
                        if(main.extra_dialog_ready(background)) {
                            main.begin_extra_dialog(background);main.start_mugetsu_after_dialog({});started=true;
                        }
                    }
                    const auto before=main.frames();
                    status=main.practice_boss_tick(target,timedown!=0,&background);
                    if(status==Status::dialogue) {
                        check(main.extra_post_dialog_blocked() && main.gengetsu_dialog_pending(),e,"missing actual Mugetsu dialogue suspension");
                        main.start_gengetsu_after_dialog(100);++handoff;
                        check(main.life().palette_tone==100 && main.boss_snapshot().palette_tone==100,e,"Gengetsu must inherit the completed dialogue tone");
                    } else if(status!=Status::advancing)break;
                    if(main.frames()!=before && !background.streams_released())background.update();
                }
                const bool orange_opening=id==0 && target.phase==2 && !target.attack;
                check(status==Status::reached && main.boss_snapshot().phase==(orange_opening ? 1 : target.phase),e,
                    ("native phase was not reached: rank="+std::to_string(rank)+" target="+std::to_string(target.phase)+
                     " actual="+std::to_string(main.boss_snapshot().phase)+" clock="+std::to_string(main.boss_snapshot().phase_frame)).c_str());
                check(handoff==unsigned(target.boss==std::uint8_t(Boss::gengetsu)),e,"wrong Extra dialogue count");
                check(!sounds && !main.run_statistics().frames && !main.items().spawned() && !main.life().hit &&
                    main.awarded_score_units()==1334567 && main.score().remaining_lives==4 && main.score().remaining_bombs==3 &&
                    main.score().stage_point_items_collected==41 && main.bullets().snapshot().graze==903 && !application.resident().graze &&
                    main.life().misses==9 && main.life().bombs_used==7 && main.scoreboard().extends==9,e,"warm-up leaked gameplay effects");
                const auto& bullets=main.bullets().snapshot();
                const auto any=[](const auto& slots){return std::any_of(slots.begin(),slots.end(),[](const auto& p){return p.flag!=0;});};
                check(!any(bullets.entities) && !any(main.gathers().snapshot().entities) &&
                    !any(main.thick_lasers().snapshot().beams) && !any(main.yuuka6_entities().snapshot().slots) &&
                    (!main.gengetsu_active() || !any(main.gengetsu()->snapshot().lasers.beams)) &&
                    (!main.reimu_active() || !any(main.reimu()->snapshot().orbs)) &&
                    (!main.kurumi_active() || !any(main.kurumi()->snapshot().rays)) &&
                    (!main.elly_active() || !main.elly()->snapshot().scythe.flag),e,"pre-roll hazards survived handoff");
                check(!bullets.clear_time && !bullets.zap_frame,e,"prior phase's clear or zap leaked through");
                if(main.elly_active() && target.phase==3)check(main.elly()->snapshot().pattern_group==target.variant,e,"wrong Elly attack group");
                if(main.marisa_active() && target.phase==2)
                    check(main.marisa()->snapshot().variant==target.variant && main.marisa()->snapshot().alive==(target.variant ? 4 : 0),e,"wrong Marisa variant/bit state");
                if(timedown) {
                    const auto& boss=main.boss_snapshot();
                    if(main.mugetsu_active())check(target.phase==2 ? main.mugetsu()->snapshot().cycle==32 : boss.phase_frame==3000,
                        e,"wrong Mugetsu Timedown counter or clock");
                    if(main.gengetsu_active())check(target.phase==8 ? boss.phase_frame==3001 : boss.patterns_or_bonus==18,
                        e,"wrong Gengetsu Timedown counter or clock");
                }
                const auto before=main.frames();
                const auto x=main.player().position().current.x;
                main.update(player::left,false);
                check(main.frames()==before+1 && main.run_statistics().frames==1 && main.player().position().current.x<x &&
                    !main.life().hit,e,"first frame did not accept movement safely");
                if(orange_opening) {
                    for(unsigned i=1;i<32;++i) {
                        check(!any(main.bullets().snapshot().entities),e,"opening rings fired during the wind-up");
                        main.update(0,false);
                    }
                    constexpr unsigned rings[]{24,48,81,108};
                    const auto& boss=main.boss_snapshot();
                    const auto& pool=main.bullets().snapshot().entities;
                    check(boss.phase==2 && std::count_if(pool.begin(),pool.end(),[&](const auto& b){
                        return b.flag==1 && b.age==0 && b.position.current.x==boss.position.current.x &&
                            b.position.current.y==boss.position.current.y;
                    })==rings[rank],e,"native opening rings missing or not fired from Orange");
                } else if(practice::enraged_start(target)) {
                    bool beam=false,volley=false;
                    const unsigned limit=id==4 ? 184u : 72u;
                    for(unsigned i=1;i<=limit && !volley;++i) {
                        beam|=any(main.thick_lasers().snapshot().beams);
                        const auto& pool=main.bullets().snapshot().entities;
                        volley=std::any_of(pool.begin(),pool.end(),[&](const auto& b){
                            if(b.flag!=1 || b.age!=0)return false;
                            if(id==0)return b.pattern==52;
                            if(id==4)return b.group==BG_RANDOM_ANGLE && b.pattern==55;
                            return b.group==BG_RING && b.final_speed==
                                (target.boss==std::uint8_t(Boss::gengetsu) && target.phase==8 ? 100 : 112);
                        });
                        if(!volley && i<limit)main.update(0,false);
                    }
                    check(volley && main.boss_snapshot().phase==target.phase,e,"native strengthened volley was not reached from the visible lead-in");
                    if(id==4)check(beam,e,"Yuuka's laser did not start live before the strengthened volley");
                } else if(target.attack) {
                    const auto emitted=[&] {
                        const auto& bullets=main.bullets().snapshot().entities;
                        const auto& lasers=main.thick_lasers().snapshot().beams;
                        const auto& crosses=main.yuuka6_entities().snapshot().slots;
                        return std::any_of(bullets.begin(),bullets.end(),[](const auto& b){return b.flag==1;}) ||
                            std::any_of(lasers.begin(),lasers.end(),[](const auto& b){return b.flag!=0;}) ||
                            std::any_of(crosses.begin(),crosses.end(),[](const auto& b){return b.flag!=0;}) ||
                            (main.marisa_active() && main.marisa()->snapshot().alive!=0);
                    };
                    for(unsigned i=0;i<370 && !emitted() && main.boss_snapshot().phase==target.phase &&
                        main.boss_snapshot().mode==target.attack-1;++i)main.update(0,false);
                    check(emitted() && main.boss_snapshot().phase==target.phase,e,"selected attack did not produce its opening");
                }
                if(timedown) {
                    const auto emits_late_ring=[&] {
                        const auto& entities=main.bullets().snapshot().entities;
                        return std::any_of(entities.begin(),entities.end(),[&](const auto& b) {
                            return b.flag==1 && (target.boss==std::uint8_t(Boss::gengetsu) && target.phase==8 ?
                                b.speed==100 && b.group==BG_RING : b.speed==112 && b.group==BG_RING);
                        });
                    };
                    for(unsigned i=0;i<64 && !emits_late_ring();++i)main.update(0,false);
                    check(emits_late_ring(),e,"native Timedown pattern did not emit its late ring");
                }
                ++entries;
            }
        }
    }
    std::cout<<"practice_boss_entries="<<entries<<'\n';
}
void replay(char** paths) {
    const auto first=read(paths[0]),map0=read(paths[1]),second=read(paths[2]),map1=read(paths[3]);
    for(unsigned character=0;character<2;++character) for(unsigned rank:{1u,3u}) {
        application::State application;auto options=application.resident().config;options.rank=rank;
        application.apply_options(options);application.start_normal(static_cast<application::Playchar>(character),application::ShotType::a);
        gameplay::State main(application,gameplay::Mode::actor_control);main.load_stage(first);stage::Background background(map0,first);
        for(unsigned tick=0;tick<20000 && !main.next_stage_requested();++tick) {
            if(main.stage1_dialog_ready(background)) main.start_orange_after_dialog();
            if(main.post_boss_dialog_pending()) main.finish_post_boss_dialog();
            const auto frame=main.frames();main.update(shot::input_shot,false,false,background.last_delta(),&background);
            if(main.frames()!=frame && !main.next_stage_requested()) background.update();
        }
        if(!main.next_stage_requested()) throw std::runtime_error("natural Stage1 did not request Stage2");
        const auto awards=main.score();const auto board=main.scoreboard();const auto generation=application.generation();const auto before=application.process_random_state();
        // Invalid STD must be rejected before any owner or process RNG changes.
        try { main.prepare_next_stage_actors({0});throw std::logic_error("bad STD passed"); }
        catch(const std::invalid_argument&) {}
        if(before!=application.process_random_state() || awards.score_delta!=main.score().score_delta || !main.next_stage_requested()) throw std::runtime_error("invalid stage partially changed owners");
        main.prepare_next_stage_actors(second);rng::Lcg32 expected(before);for(unsigned i=0;i<353;++i) expected.next_byte();
        if(application.generation()!=generation || application.process_random_state()!=expected.state() || main.frames()!=0 || main.random_cursor()!=0) throw std::runtime_error("stage2 replaced MAIN or reseeded/refilled RNG incorrectly");
        if(main.score().power!=awards.power || main.score().power_overflow!=awards.power_overflow || main.score().score_delta!=awards.score_delta || main.scoreboard().digits!=board.digits || main.scoreboard().hiscore!=board.hiscore || main.scoreboard().performance!=board.performance) throw std::runtime_error("stage2 reset persistent gameplay awards");
        if(main.score().stage_point_items_collected || main.score().dream_items_collected || main.score().dream_score || main.bullets().snapshot().graze || main.orange_active()) throw std::runtime_error("stage2 retained old stage owners");
        if(main.player().position().current.x!=3072 || main.player().position().current.y!=5120 || main.midboss_state().hp!=750 || main.midboss_state().start_frame!=2600 || main.midboss_state().position.current.y!=-512) throw std::runtime_error("stage2 position/midboss seed differs");
        const auto& prepared_boss=main.boss_snapshot();
        if(main.boss_active() || prepared_boss.position.current.y!=1296 ||
           prepared_boss.hitbox_radius.y!=384 || prepared_boss.timed_out!=1 ||
           prepared_boss.additional[0]!=(rank==1 ? 128 : 8))
            throw std::runtime_error("stage2 query returned the preceding inactive boss");
        stage::Background next_background(map1,second);
        bool activated=false,completed=false;unsigned draws=0,gather_requests=0,bomb_requests=0;
        for(unsigned tick=0;tick<20000 && !main.stage2_dialog_ready(next_background);++tick) {
            const auto frame=main.frames();main.update(shot::input_shot,false,false,next_background.last_delta(),&next_background);
            if(frame==2600) {
                if(!main.midboss_state().active || main.midboss_state().phase_frame!=1) throw std::runtime_error("Stage2 midboss activation did not enter actual callback");
                activated=true;
            }
            if(activated && !main.midboss_state().active) completed=true;
            if(main.midboss_state().active) draws+=main.midboss_draws().size();
            for(const auto& event:main.midboss_events()) {
                gather_requests+=event.type==midboss::EventType::gather;
                bomb_requests+=event.type==midboss::EventType::item;
            }
            if(main.frames()!=frame) next_background.update();
        }
        const auto stopped=main.frames();const auto cursor=main.random_cursor();const auto score=main.awarded_score_units();
        for(unsigned i=0;i<3;++i) main.update(shot::input_shot|player::left,false,false,0,&next_background);
        if(!activated || !completed || !draws || !main.stage2_dialog_ready(next_background) || main.frames()!=stopped || main.random_cursor()!=cursor || main.awarded_score_units()!=score || main.midboss_state().active || main.midboss().snapshot().active) throw std::runtime_error("Stage2 midboss or pre-Kurumi dialog frontier differs");
        std::cout<<"Stage2 actors character="<<character<<" rank="<<rank<<" frame="<<stopped<<" power="<<+main.score().power<<" pending="<<main.score().score_delta<<" score="<<score<<" rng="<<application.process_random_state()<<" generation="<<generation<<" midboss_draws="<<draws<<" gather_requests="<<gather_requests<<" bomb_requests="<<bomb_requests<<" boundary=kurumi_dialog_pending\n";
    }
}
}
int main(int argc,char** argv) {
    try {
        if(argc==6 && std::string(argv[1])=="--stage2-actors") replay(argv+2);
        else if(argc==3 && std::string(argv[1])=="--vectors") {
            std::ifstream file(argv[2]);if(!file) throw std::runtime_error("cannot read session vectors");char op;
            while(file>>op) {
                if(op=='R' || op=='Q') { std::uint32_t seed,pending;unsigned marker,clear,offset;file>>seed>>marker>>pending>>clear>>offset;if(!file) throw std::runtime_error("short reset vector");reset(seed,marker,pending,clear,offset,true,op=='Q' ? 2 : 1); }
                else if(op=='M') { unsigned marker;file>>marker;if(!file) throw std::runtime_error("short midboss seed");check_midboss(marker); }
                else throw std::runtime_error("unknown session vector");
            }
        } else {
            reset(318,255,1997011721,20,0x12ff,false);
            check_stage3_dialog_waves();
            check_practice_seek();
            check_practice_bosses();
            std::cout<<"stage_actors=REINITIALIZED pending_score=PRESERVED rng_draws=353 stage2_midboss=2600 pointer_bits=64\n";
        }
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}
