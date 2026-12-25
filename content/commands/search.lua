function cmd_search(pc, args)
  pc:tell("You search carefully.")
  pc:act{ action = "search", distance = 2,
          direction = args.dir or "all", filter = { "wall" } }
end
