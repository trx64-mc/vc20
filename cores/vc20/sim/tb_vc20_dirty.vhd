-- T350 S12: the dirty map of the flash cartridges (vc20_dirty) behind the register block (vc20_regs) as the app uses it: the chip marks pieces on sys_clk at random times
-- (one piece, two, a sector's 16), the app tests and clears pieces and the "any" flag on cpu_clk, the two clocks not related. Random, also with marks that come at the
-- very time of a test; a scoreboard says for every answer what the marks that are certainly before the test and those that may be before it allow: a mark that is
-- certainly before a test must be reported by it or an earlier one (no mark is lost), a 1 needs a mark (no mark from nowhere), a mark after the test's read stays for the
-- next. Fails on a lost or invented mark, on a command that is never answered, and on the "any" flag that misses a mark.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity tb_vc20_dirty is
end entity;

architecture sim of tb_vc20_dirty is
  signal sys_clk, cpu_clk : std_logic := '0';
  signal done : boolean := false;
  signal mk_go : std_logic := '0';
  signal mk_piece : unsigned(10 downto 0) := (others => '0');
  signal mk_cnt : unsigned(11 downto 0) := (others => '0');
  signal clr : std_logic := '0';
  signal d_idx : std_logic_vector(10 downto 0);
  signal d_cmd, d_any_clr, d_res, d_ack, d_any : std_logic;
  signal cw_we, cw_re : std_logic := '0';
  signal cw_addr : std_logic_vector(16 downto 0) := (others => '0');
  signal cw_wdata : std_logic_vector(7 downto 0) := (others => '0');
  signal cw_rdata : std_logic_vector(7 downto 0);
  signal flash_busy : std_logic := '0';
  signal marks_done : boolean := false;
  type int_arr is array (0 to 2047) of integer;
  shared variable first_unrep, last_mark : int_arr := (others => -1);
  shared variable opt : boolean_vector(0 to 2047) := (others => false);
  shared variable pt, pres, pfirst, plast : int_arr := (others => -1);                 -- the last test of a piece: when, and what it said
  shared variable any_mark_t : integer := -1;          -- the time of the last mark
  shared variable fails : integer := 0;
  shared variable n_tests, n_one, n_race : integer := 0;
begin
  sys_clk <= not sys_clk after 7.93 ns when not done;
  cpu_clk <= not cpu_clk after 5 ns when not done;

  dut_d : entity work.vc20_dirty
    port map (clk => sys_clk, clr => clr, mk_go => mk_go, mk_piece => mk_piece, mk_cnt => mk_cnt, idx => d_idx, cmd_tgl => d_cmd, any_tgl => d_any_clr,
              res => d_res, ack_tgl => d_ack, any_q => d_any);
  dut_r : entity work.vc20_regs
    port map (clk => cpu_clk, we => cw_we, re => cw_re, addr => cw_addr, wdata => cw_wdata, rdata => cw_rdata, ack => open, irq => open,
              build => x"00000000", ddr_cal => (others => '0'), px_we => open, px_re => open, px_rdata => x"00",
              ev_vsync => '0', ev_flip => '0', ev_frame => '0', ctrl => open, cart_ctrl => open, cart_type => open, cart_map => open,
              cart_miss => (others => '0'), cart_hold => (others => '0'), dirty_idx => d_idx, dirty_cmd => d_cmd, dirty_any_clr => d_any_clr,
              dirty_res => d_res, dirty_ack => d_ack, dirty_any => d_any, flash_busy => flash_busy, ram_ext => open, ram_ro => open, fb_base => open,
              fb_stride => open, tape_pin => open, pot_pins => open, system => open, status => x"00", frames => (others => '0'), cpuaddr => (others => '0'),
              fb_latest => x"00", fb_seq => x"00", fb_over => (others => '0'));

  -- the marks: random pieces from a small set (so that they meet the tests), random counts, random gaps, quiet stretches
  marks : process
    variable lfsr : unsigned(31 downto 0) := x"0BADF00D";
    variable gap, cnt, lo, t : integer;
    impure function rnd (m : integer) return integer is
    begin
      lfsr := lfsr(30 downto 0) & (lfsr(31) xor lfsr(21) xor lfsr(1) xor lfsr(0));
      lfsr := lfsr(30 downto 0) & (lfsr(31) xor lfsr(21) xor lfsr(1) xor lfsr(0));
      lfsr := lfsr(30 downto 0) & (lfsr(31) xor lfsr(21) xor lfsr(1) xor lfsr(0));
      return to_integer(lfsr(23 downto 0)) mod m;
    end function;
  begin
    wait for 100 ns;
    for ev in 0 to 5000 loop
      case rnd(8) is
        when 4 | 5 => cnt := 2;
        when 6 => cnt := 16;
        when others => cnt := 1;
      end case;
      lo := rnd(6) * 3 + rnd(2);                        -- pieces 0 .. 17
      if rnd(10) = 0 then lo := 2040 + rnd(6); end if;
      if cnt = 16 and lo > 10 then lo := 0; end if;
      wait until rising_edge(sys_clk);
      mk_go <= '1'; mk_piece <= to_unsigned(lo, 11); mk_cnt <= to_unsigned(cnt, 12);
      t := now / 1 ns;
      for p in lo to lo + cnt - 1 loop
        if first_unrep(p) = -1 then first_unrep(p) := t; end if;
        last_mark(p) := t;
      end loop;
      any_mark_t := t;
      wait until rising_edge(sys_clk);
      mk_go <= '0';
      -- the gap: a mark does not come while two are in hand (a count of 16 takes 16 clocks)
      gap := 6 + rnd(30);
      if cnt = 16 then gap := gap + 20; end if;
      if rnd(12) = 0 then gap := gap + 400; end if;         -- a quiet stretch
      for i in 1 to gap loop wait until rising_edge(sys_clk); end loop;
    end loop;
    marks_done <= true;
    wait;
  end process;

  stim : process
    variable lfsr : unsigned(31 downto 0) := x"C0FFEE11";
    impure function rnd (m : integer) return integer is
    begin
      lfsr := lfsr(30 downto 0) & (lfsr(31) xor lfsr(21) xor lfsr(1) xor lfsr(0));
      lfsr := lfsr(30 downto 0) & (lfsr(31) xor lfsr(21) xor lfsr(1) xor lfsr(0));
      return to_integer(lfsr(23 downto 0)) mod m;
    end function;
    procedure cwwrite (a : integer; d : integer) is
    begin
      wait until rising_edge(cpu_clk);
      cw_addr <= std_logic_vector(to_unsigned(a, 17)); cw_wdata <= std_logic_vector(to_unsigned(d, 8)); cw_we <= '1';
      wait until rising_edge(cpu_clk); cw_we <= '0';
    end procedure;
    procedure cwread (a : integer; r : out integer) is
    begin
      wait until rising_edge(cpu_clk);
      cw_addr <= std_logic_vector(to_unsigned(a, 17)); cw_re <= '1';
      wait until rising_edge(cpu_clk); cw_re <= '0';
      wait until rising_edge(cpu_clk); wait until rising_edge(cpu_clk); wait until rising_edge(cpu_clk);
      r := to_integer(unsigned(cw_rdata));
    end procedure;
    constant M : integer := 150;                        -- ns: a mark this much before a command is certainly in the map (the command is taken some 50 ns after it is written)
    variable q, n, ti, tc, p : integer;
    variable res, definite, ambig : boolean;
    variable any_clr_t : integer := -1;
  begin
    wait for 500 ns;
    for k in 0 to 4000 loop
      if rnd(10) = 0 then                               -- the any flag: read, check, sometimes clear
        cwread(16#0DA#, q);
        ti := now / 1 ns;
        if any_clr_t >= 0 then
          if any_mark_t > any_clr_t + M and any_mark_t < ti - M and ((q / 2) mod 2) = 0 then
            report "FAIL: the any flag misses a mark" severity error; fails := fails + 1;
          end if;
          if any_mark_t < any_clr_t - M and ti > any_clr_t + M and ((q / 2) mod 2) = 1 then
            report "FAIL: the any flag is set without a mark since its clear" severity error; fails := fails + 1;
          end if;
        end if;
        if rnd(2) = 0 then
          cwwrite(16#0DA#, 2);
          any_clr_t := now / 1 ns;
          wait for 300 ns;
        end if;
      else
        if rnd(4) = 0 then p := 2040 + rnd(6); else p := rnd(6) * 3 + rnd(2); end if;
        cwwrite(16#0D8#, p mod 256); cwwrite(16#0D9#, p / 256);
        ti := now / 1 ns;
        cwwrite(16#0DA#, 1);
        n := 0;
        loop
          cwread(16#0DA#, q);
          exit when (q / 4) mod 2 = 0 or n > 400;
          n := n + 1;
        end loop;
        tc := now / 1 ns;
        if n > 400 then
          report "FAIL: a dirty command is never answered" severity error; fails := fails + 1;
        else
          res := (q mod 2) = 1;
          n_tests := n_tests + 1;
          definite := first_unrep(p) /= -1 and first_unrep(p) <= ti - M;
          ambig := last_mark(p) > ti - M and last_mark(p) <= tc and (first_unrep(p) /= -1);
          if res then n_one := n_one + 1; end if;
          if ambig and not definite then n_race := n_race + 1; end if;
          if (not res) and definite then
            report "FAIL: a mark of piece " & integer'image(p) & " is lost (made at " & integer'image(first_unrep(p)) & " ns, tested at " & integer'image(ti) & " ns)" severity error;
            fails := fails + 1;
            first_unrep(p) := -1; opt(p) := false;
          elsif res and not (definite or ambig or opt(p)) then
            report "FAIL: piece " & integer'image(p) & " is reported without a mark (tested at " & integer'image(ti) & ".." & integer'image(tc) & " ns, last mark " & integer'image(last_mark(p)) &
                   " ns, the test before at " & integer'image(pt(p)) & " ns said " & integer'image(pres(p)) & ")" severity error;
            fails := fails + 1;
          end if;
          pt(p) := ti; pres(p) := 1 when res else 0; pfirst(p) := first_unrep(p); plast(p) := last_mark(p);
          if res then
            first_unrep(p) := -1;
            opt(p) := definite and ambig;                  -- a mark at the time of the test may have stayed
          else
            opt(p) := false;
          end if;
        end if;
      end if;
      wait for (50 + rnd(400)) * 1 ns;
    end loop;
    -- the end: no more marks, every piece gets a last test, none may be lost
    wait until marks_done;
    wait for 5 us;
    for pp in 0 to 17 loop
      cwwrite(16#0D8#, pp); cwwrite(16#0D9#, 0); cwwrite(16#0DA#, 1);
      n := 0; loop cwread(16#0DA#, q); exit when (q / 4) mod 2 = 0 or n > 400; n := n + 1; end loop;
      if (q mod 2) = 0 and first_unrep(pp) /= -1 then
        report "FAIL: a mark of piece " & integer'image(pp) & " is lost at the end" severity error; fails := fails + 1;
      end if;
    end loop;
    report "ok   " & integer'image(n_tests) & " tests, " & integer'image(n_one) & " reported a mark, " & integer'image(n_race) & " with a mark at the time of the test";
    if fails = 0 then report "PASS tb_vc20_dirty"; else report "FAILED tb_vc20_dirty: " & integer'image(fails) severity error; end if;
    done <= true;
    wait;
  end process;
end architecture;
