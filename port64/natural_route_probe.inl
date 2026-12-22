// Maintained headless route control: ordinary FrontEnd, key inputs only.
// No target/game-state writes or actor-control hit suppression.
void run_natural_route_checks(const PiImage& background,const CdgSheet& numerals,
    const CdgSheet& labels,const CdgSheet& cursors,const PiImage& selection_background,
    const CdgSheet& portraits,const MainAssets& assets,const std::string& output) {
    namespace fs=std::filesystem;
    unsigned rank=0,character=0,limit=150000,render_every=0,continues_allowed=0,extra=0,shot_type=0,pilot=0;
    std::ifstream plan(fs::path(assets.save_directory)/"route-plan.txt");
    require_view(bool(plan>>rank>>character>>limit>>render_every>>continues_allowed>>extra),"six-field route plan required");
    plan>>std::ws;
    if(plan.peek()!=std::char_traits<char>::eof()) {
        require_view(bool(plan>>shot_type),"invalid optional shot type");plan>>std::ws;
        if(plan.peek()!=std::char_traits<char>::eof()) {
            require_view(bool(plan>>pilot),"invalid optional pilot");plan>>std::ws;
        }
    }
    require_view(plan.peek()==std::char_traits<char>::eof() && extra<=1 && rank<4 && character<2 &&
                 shot_type<2 && pilot<=1 && render_every<=1 && limit>0 && limit<=500000 && assets.muted,"invalid route plan/mute");
    const fs::path out(output);require_view(!fs::exists(out),"fresh route output required");fs::create_directories(out);
    const auto finish_output=[](std::ofstream& stream,const char* error) {
        stream.flush();const bool flushed=bool(stream);stream.close();
        require_view(flushed && bool(stream),error);
    };
    std::ofstream inputs(out/"inputs.txt",std::ios::binary),trace(out/"state.txt",std::ios::binary);
    std::ofstream received;
    const bool observe_received=fs::exists(fs::path(assets.save_directory)/"route-observe.txt");
    if(observe_received) {
        received.open(out/"received.txt",std::ios::binary);
        received<<"# tick generation stage frame previous_player_input previous_consumed_input\n";
    }
    std::ofstream entry_state,post_state;
    const bool observe_entry=fs::exists(fs::path(assets.save_directory)/"route-entry-observe.txt");
    const bool observe_post=fs::exists(fs::path(assets.save_directory)/"route-post-observe.txt");
    constexpr const char* state_columns=
        "program generation stage live_main pause frame player_input consumed_input "
        "playchar shot_type rank turbo credit_lives credit_bombs remaining_lives remaining_bombs "
        "x_subpixel y_subpixel rng_state_hex rng_cursor rng_ring_hex\n";
    if(observe_entry) {
        entry_state.open(out/"entry-state.txt",std::ios::binary);
        require_view(bool(entry_state),"route entry-state output unavailable");
        entry_state<<"# MAIN after menu handoff, before the first route advance; RNG is current state, not the initial seed\n"
                   <<"# "<<state_columns;
    }
    if(observe_post) {
        post_state.open(out/"post-state.txt",std::ios::binary);
        require_view(bool(post_state),"route post-state output unavailable");
        post_state<<"# post-host-advance; not a world-commit marker; saved inputs can be stale\n"
                  <<"# tick "<<state_columns;
    }
    std::ofstream startup_inputs(out/"startup-inputs.txt",std::ios::binary),menu_inputs(out/"menu-inputs.txt",std::ios::binary);
    require_view(bool(inputs) && bool(trace) && (!observe_received || bool(received)) && bool(startup_inputs) && bool(menu_inputs),"route output unavailable");
    const auto replay_path=fs::path(assets.save_directory)/"route-replay.txt";
    const bool replay=fs::exists(replay_path);
    std::ifstream tape;
    if(replay) {tape.open(replay_path,std::ios::binary);require_view(bool(tape),"route replay unavailable");}
    // Host replay remains separate from explicitly supplied physical samples.
    // The legacy tape holds one sample per tick; the strict tape supplies one
    // sample and operation per poll, preceded by the expected count per tick.
    const auto sampled_path=fs::path(assets.save_directory)/"route-sampled.txt";
    const auto strict_path=fs::path(assets.save_directory)/"route-sampled-polls.txt";
    const bool legacy_sampled=fs::exists(sampled_path),strict_sampled=fs::exists(strict_path);
    require_view(!legacy_sampled || !strict_sampled,"choose one sampled route format");
    const bool sampled=legacy_sampled || strict_sampled;
    const bool observe_polls=fs::exists(fs::path(assets.save_directory)/"route-poll-observe.txt");
    require_view(!observe_polls || sampled,"poll observer requires sampled route");
    require_view(!sampled || replay,"sampled route requires host replay");
    std::ifstream samples;
    std::ofstream polls,poll_counts;
    if(sampled) {
        samples.open(strict_sampled ? strict_path : sampled_path,std::ios::binary);
        require_view(bool(samples),"sampled route unavailable");
        poll_counts.open(out/"poll-counts.txt",std::ios::binary);
        require_view(bool(poll_counts),"poll count output unavailable");
        poll_counts<<"# TH04_POLL_COUNTS 1\n# tick actual_polls\n";
    }
    if(observe_polls) {
        polls.open(out/"polls.txt",std::ios::binary);
        polls<<(strict_sampled ? "# sampled route; per-poll physical samples\n" : "# sampled route; physical sample held constant within tick\n")
             <<"# tick ordinal operation key7 key9 key8 key5 key2 key0 key3 key6 shift joystick_enabled joystick_pins before_actions before_shift after_actions after_shift\n";
        require_view(bool(polls),"poll output unavailable");
    }
    // Only the explicitly rendered diagnostic records cost. The interactive
    // path and ordinary logical replay have no extra output or clock sampling.
    std::ofstream costs;
    if(render_every) {
        costs.open(out/"render-cost.tsv",std::ios::binary);
        require_view(bool(costs),"route render cost output unavailable");
        costs<<"tick stage frame scene bullets turbo before after advance_ns repaint_ns\n";
    }
    th04::portable::configuration::HostStore config(assets.save_directory);
    if(config.setup_required()) {
        config.complete_setup(2,1);auto options=config.options();options.rank=std::uint8_t(rank);
        options.lives=6;options.bombs=2;options.turbo=true;config.save(options,false);
    }
    FrontEnd scene(background,numerals,labels,cursors,selection_background,portraits,&assets,gameplay::Mode::ordinary);
    scene.enable_configuration();scene.enable_registration();
    unsigned ticks=0;while(scene.startup_scene() && ticks<3000) {
        startup_inputs<<ticks++<<" 0 0\n";scene.advance(0,false,render_every!=0);
    }
    require_view(ticks<3000 && !scene.setup_scene(),"natural route startup failed");
    scene.repaint();write_bmp((out/"startup-menu.bmp").string(),scene.frame());
    const auto menu_tape_path=fs::path(assets.save_directory)/"route-menu-host.txt";
    if(fs::exists(menu_tape_path)) {
        struct MenuDevice final : host_joystick::Device {
            std::uint8_t pins=0xff;
            host_joystick::Sample read() override {return {0,pins};}
        };
        auto device=std::make_unique<MenuDevice>();auto* physical=device.get();
        host_joystick::Joystick joystick(std::move(device));
        std::ifstream menu_tape(menu_tape_path,std::ios::binary);
        require_view(bool(menu_tape),"menu host tape unavailable");
        unsigned tick=0;
        while(!scene.live_main()) {
            unsigned number,pins;
            require_view(tick<3000 && bool(menu_tape>>number>>pins) && number==tick && pins<=255,
                         "menu host tape input/order/width");
            physical->pins=std::uint8_t(pins);joystick.update(true);
            menu_inputs<<tick<<' '<<pins<<' '<<unsigned(joystick.edges())<<' '<<unsigned(scene.program())<<'\n';
            require_view(!joystick_menu(scene,joystick),"menu host tape requested exit");
            if(!scene.live_main())scene.advance(joystick.host_actions(),false,render_every!=0);
            ++tick;
        }
        menu_tape>>std::ws;
        require_view(!menu_tape.bad() && menu_tape.peek()==std::char_traits<char>::eof(),"menu host tape trailing input or read failure");
    } else {
        const auto press=[&](menu::Input key){menu_inputs<<unsigned(key)<<'\n';scene.input(key);};
        if(extra){require_view(scene.menu_state().extra_unlocked(),"Extra requires a physically earned normal clear");press(menu::Input::down);}
        press(menu::Input::confirm);if(character)press(menu::Input::right);
        press(menu::Input::confirm);if(shot_type)press(menu::Input::down);press(menu::Input::confirm);
    }
    require_view(scene.live_main() && scene.main_state().mode()==gameplay::Mode::ordinary,"ordinary MAIN entry required");
    require_view(unsigned(scene.resident().playchar)==character && unsigned(scene.resident().shot_type)==shot_type,
                 "route entered a different character or shot");
    const auto observe_main=[&](std::ostream& log) {
        const auto& resident=scene.resident();
        log<<unsigned(scene.program())<<' '<<scene.generation()<<' '<<unsigned(resident.stage)<<' '
           <<unsigned(scene.live_main())<<' '<<unsigned(scene.pause_active());
        if(scene.live_main()) {
            const auto& state=scene.main_state();const auto& stock=state.score();
            const auto& pos=state.player().position().current;
            log<<' '<<state.frames()<<' '<<state.player_input()<<' '<<state.consumed_input()<<' '
               <<unsigned(resident.playchar)<<' '<<unsigned(resident.shot_type)<<' '<<unsigned(state.rank())<<' '
               <<unsigned(state.turbo())<<' '<<unsigned(resident.credit_lives)<<' '<<unsigned(resident.credit_bombs)<<' '
               <<unsigned(stock.remaining_lives)<<' '<<unsigned(stock.remaining_bombs)<<' '<<pos.x<<' '<<pos.y<<' ';
            constexpr char digits[]="0123456789abcdef";
            const auto rng=scene.process_random_state();
            for(int shift=28;shift>=0;shift-=4)log.put(digits[(rng>>shift)&15u]);
            log<<' '<<state.random_cursor()<<' ';
            for(auto byte:state.random_ring_bytes())log<<digits[byte>>4]<<digits[byte&15u];
        } else {
            log<<" - - - - - - - - - - - - - - - -";
        }
        log<<'\n';
    };
    if(observe_entry) {
        observe_main(entry_state);
        finish_output(entry_state,"route entry-state output write failed");
    }
    std::ofstream updates;
    unsigned completed_updates=0;
    if(fs::exists(fs::path(assets.save_directory)/"route-update-observe.txt")) {
        updates.open(out/"updates.txt",std::ios::binary);
        require_view(bool(updates),"route updates output unavailable");
        updates<<"# after score and resource publication, before frontend teardown\n# tick "<<state_columns;
        scene.main_state().set_update_observer([&](const gameplay::State&) {
            updates<<ticks<<' ';
            observe_main(updates);
            ++completed_updates;
        });
    }
    unsigned last_stage=99,last_generation=99,last_go=0,continue_visits=0,ending_visits=0,registration_visits=0,extra_visits=0;
    std::uint64_t total_polls=0;unsigned host_advances=0;
    bool was_go=false,was_ending=false,was_registration=false,was_extra=false,fresh_op=false;
    for(ticks=0;ticks<limit;++ticks) {
        std::uint16_t keys=0;bool shift=false;
        if(scene.live_main()) {
            const auto& s=scene.main_state();const auto& p=s.player().position();
            // These values precede this advance; stalls and generation changes
            // mean they cannot be attributed to this tick or the prior tick.
            if(observe_received)received<<ticks<<' '<<scene.generation()<<' '<<unsigned(scene.resident().stage)<<' '<<s.frames()<<' '
                <<s.player_input()<<' '<<s.consumed_input()<<'\n';
            const auto* go=s.game_over();
            if(go) {
                if(!was_go){++continue_visits;last_go=ticks;}was_go=true;
                if(!replay)keys=(ticks-last_go)%20<10 ? (continue_visits<=continues_allowed ? shot::input_shot : 0x2000) : 0;
            } else if(!replay && pilot==1) {
                // A stationary held shot exercises ordinary hits and death
                // without writing any player, actor or life state. Dialog
                // ownership still receives released/pressed shot keys.
                was_go=false;
                keys=scene.dialog_status()==dialog::Status::idle || ticks%20<10 ? shot::input_shot : 0;
            } else if(!replay) {
                was_go=false;
                const auto advice=th04::portable::route_advice::observe(s);
                keys=advice.held;shift=advice.shift;
                // Dialogues require release/press gates, so the same recorded
                // shot key pulses during their ordinary blocking ownership.
                if(scene.dialog_status()!=dialog::Status::idle)keys=(ticks%20<10 ? shot::input_shot : 0);
            } else was_go=false;
            trace<<ticks<<' '<<scene.generation()<<' '<<unsigned(scene.resident().stage)<<' '<<s.frames()<<' '
                <<p.current.x<<' '<<p.current.y<<' '<<unsigned(s.score().remaining_lives)<<' '
                <<unsigned(s.score().remaining_bombs)<<' '<<unsigned(s.score().power)<<' '
                <<unsigned(s.life().misses)<<' '<<unsigned(s.life().bombs_used)<<' '
                <<unsigned(s.life().invincibility)<<' '<<unsigned(s.life().respawn_time)<<' '
                <<unsigned(s.boss_active())<<' '<<(s.boss_active() ? unsigned(s.boss_snapshot().phase) : 0)<<' '
                <<(s.boss_active() ? s.boss_snapshot().hp : 0)<<' '<<unsigned(bool(go))<<' '
                <<s.awarded_score_units()<<' '<<unsigned(scene.dialog_status())<<'\n';
            if(scene.resident().stage!=last_stage || scene.generation()!=last_generation) {
                scene.repaint();write_bmp((out/("stage-"+std::to_string(scene.resident().stage)+"-generation-"+std::to_string(scene.generation())+".bmp")).string(),scene.frame());
                last_stage=scene.resident().stage;last_generation=scene.generation();
            }
        } else {
            if(scene.ending() && !was_ending) {
                ++ending_visits;std::ofstream name(out/"ending-name.txt",std::ios::binary);
                require_view(bool(name),"route ending name output unavailable");
                name<<scene.ending()->script_name()<<'\n';finish_output(name,"route ending name output write failed");
            }
            if(scene.extra_route() && !was_extra)++extra_visits;
            was_extra=bool(scene.extra_route());
            if(scene.registration_scene() && !was_registration)++registration_visits;
            was_ending=bool(scene.ending());was_registration=bool(scene.registration_scene());
            if(!replay)keys=ticks%20<10 ? (scene.registration_scene() ? 0x2000 : shot::input_shot) : 0;
            trace<<ticks<<' '<<scene.generation()<<' '<<unsigned(scene.program())<<" CHILD "<<unsigned(was_ending)<<' '<<unsigned(was_registration)<<'\n';
            if(scene.program()==application::Program::op && scene.generation()>2 && !scene.startup_scene()) {
                fresh_op=true;scene.repaint();write_bmp((out/"fresh-op.bmp").string(),scene.frame());break;
            }
        }
        if(replay) {
            unsigned number,recorded_keys,recorded_shift;
            require_view(bool(tape>>number>>recorded_keys>>recorded_shift) && number==ticks && recorded_keys<=65535 && recorded_shift<=1,
                "route replay input/order/width");
            keys=std::uint16_t(recorded_keys);shift=recorded_shift!=0;
        }
        inputs<<ticks<<' '<<keys<<' '<<unsigned(shift)<<'\n';
        pc98_input::Sample physical;
        unsigned ordinal=0,observed_ordinal=0,expected_polls=0;
        const auto read_unsigned=[&](unsigned maximum) {
            std::string token;require_view(bool(samples>>token) && !token.empty(),"sampled route input missing");
            unsigned value=0;
            for(const char c:token) {
                require_view(c>='0' && c<='9',"sampled route invalid integer");
                const unsigned digit=unsigned(c-'0');
                require_view(digit<=maximum && value<=(maximum-digit)/10,"sampled route integer width");
                value=value*10+digit;
            }
            return value;
        };
        const auto read_physical=[&]() {
            pc98_input::Sample sample;
            for(const auto group:std::array<unsigned,8>{{7,9,8,5,2,0,3,6}})
                sample.keys[group]=std::uint8_t(read_unsigned(255));
            sample.shift=read_unsigned(1)!=0;sample.joystick_enabled=read_unsigned(1)!=0;
            sample.joystick_pins=std::uint8_t(read_unsigned(255));
            return sample;
        };
        if(sampled) {
            require_view(read_unsigned(500000)==ticks,"sampled route input order");
            if(strict_sampled)expected_polls=read_unsigned(65535);
            else physical=read_physical();
        }
        const pc98_input::SampleSource source=[&](pc98_input::Operation operation) {
            if(strict_sampled) {
                require_view(ordinal<expected_polls,"sampled route unexpected poll");
                require_view(read_unsigned(65535)==ordinal,"sampled route poll order");
                std::string expected_operation;
                require_view(bool(samples>>expected_operation) &&
                    expected_operation==(operation==pc98_input::Operation::reset ? "reset" : "sense"),"sampled route poll operation");
                physical=read_physical();
            }
            ++ordinal;return physical;
        };
        const pc98_input::Observer observer=[&](const pc98_input::Observation& observation) {
            polls<<ticks<<' '<<observed_ordinal++<<' '<<(observation.operation==pc98_input::Operation::reset ? "reset" : "sense");
            for(const auto group:std::array<unsigned,8>{{7,9,8,5,2,0,3,6}})polls<<' '<<unsigned(observation.physical.keys[group]);
            polls<<' '<<unsigned(observation.physical.shift)<<' '<<unsigned(observation.physical.joystick_enabled)<<' '
                <<unsigned(observation.physical.joystick_pins)<<' '<<observation.before.actions<<' '<<unsigned(observation.before.shift)<<' '
                <<observation.after.actions<<' '<<unsigned(observation.after.shift)<<'\n';
        };
        const auto advance=[&](bool repaint) {
            if(sampled)scene.advance_sampled(keys,shift,source,repaint,observe_polls ? observer : pc98_input::Observer{});
            else scene.advance(keys,shift,repaint);
        };
        if(render_every) {
            const auto before=scene.slowdown();const auto begin=host_window::now_ns();
            advance(true);
            const auto end=host_window::now_ns();
            const auto snapshot=scene.window_snapshot();
            // A second, warm repaint isolates drawing from simulation/audio.
            // It must not mutate logical state (also covered by route replay).
            const auto paint_begin=host_window::now_ns();scene.repaint();
            const auto paint_end=host_window::now_ns();
            costs<<ticks<<' '<<snapshot.stage<<' '<<snapshot.frame<<' '<<snapshot.scene<<' '
                <<snapshot.bullets<<' '<<(scene.live_main() ? scene.main_state().turbo() : false)<<' '
                <<before<<' '<<scene.slowdown()<<' '<<end-begin<<' '<<paint_end-paint_begin<<'\n';
        } else advance(false);
        if(observe_post) {
            post_state<<ticks<<' ';
            observe_main(post_state);
        }
        if(sampled) {
            require_view(!strict_sampled || ordinal==expected_polls,"sampled route missing poll");
            require_view(!observe_polls || observed_ordinal==ordinal,"sampled route observer count mismatch");
            poll_counts<<ticks<<' '<<ordinal<<'\n';
            ++host_advances;total_polls+=ordinal;
        }
        if(ticks%4096==0)std::cout<<"NATURAL exploration tick "<<ticks<<" stage "<<unsigned(scene.resident().stage)<<" generation "<<scene.generation()<<std::endl;
    }
    if(replay) {
        tape>>std::ws;const auto next=tape.peek();
        require_view(!tape.bad() && next==std::char_traits<char>::eof(),"route replay trailing input or read failure");
    }
    if(sampled) {
        samples>>std::ws;const auto next=samples.peek();
        require_view(!samples.bad() && next==std::char_traits<char>::eof(),"sampled route trailing input or read failure");
    }
    finish_output(inputs,"route inputs output write failed");
    finish_output(trace,"route state output write failed");
    finish_output(startup_inputs,"route startup inputs output write failed");
    finish_output(menu_inputs,"route menu inputs output write failed");
    if(observe_received)finish_output(received,"route received output write failed");
    if(observe_post)finish_output(post_state,"route post-state output write failed");
    if(updates.is_open()) {
        updates<<"# END updates="<<completed_updates<<'\n';
        finish_output(updates,"route updates output write failed");
    }
    if(observe_polls)finish_output(polls,"route polls output write failed");
    if(sampled) {
        poll_counts<<"# END ticks="<<host_advances<<" polls="<<total_polls<<'\n';
        finish_output(poll_counts,"route poll count output write failed");
    }
    if(render_every)finish_output(costs,"route render cost output write failed");
    std::ofstream result(out/"result.txt",std::ios::binary);
    require_view(bool(result),"route result output unavailable");
    result<<"ticks "<<ticks<<" fresh_op "<<fresh_op<<" gameover_visits "<<continue_visits<<" ending_visits "<<ending_visits<<" registration_visits "<<registration_visits<<" extra_visits "<<extra_visits<<" render_every "<<render_every<<'\n';
    finish_output(result,"route result output write failed");
    std::cout<<"NATURAL exploration finished tick "<<ticks<<" fresh OP "<<fresh_op<<" ending "<<ending_visits<<std::endl;
}
